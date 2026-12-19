//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::oauth2 against an authorization server of Go's standard library on
// the loopback (go_oauth/main.go): the authorization code grant with PKCE
// (the redirect followed by hand, the state kept, the verifier checked),
// client_secret_basic and _post and a public client, client credentials,
// refresh (the refresh token rotated, kept when the server sends none), the
// device flow (authorization_pending, slow_down, access_denied, a stop),
// revocation and introspection, the server's errors as oauth2::error, a
// token source shared by many tasks (one refresh), and its http::client
// (Bearer on every request, a 401 invalid_token refreshed once). PKCE by
// RFC 7636 Appendix B. The boundaries against a server of the library's.
#include <sgcl/encoding/base64.h>
#include <tests/net/oauth2/go_as.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace sgcl;
using oauth2_test::GoAs;
using oauth2_test::text;


TEST(OAuth2_Tests, PkceOfTheRfc) {
    // RFC 7636 Appendix B: the verifier and its S256 challenge
    auto h = crypto::sha256::of(sgcl::string("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"));
    EXPECT_EQ(text(encoding::base64::raw_url.encode(span<const byte>(h.data(), h.size()))), "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    auto p = net::oauth2::pkce::generate();
    EXPECT_EQ(p.verifier.size(), 43u);
    auto h2 = crypto::sha256::of(p.verifier.as_span());   // a secret_text (DESIGN 1608): its bytes
    EXPECT_EQ(p.challenge, encoding::base64::raw_url.encode(span<const byte>(h2.data(), h2.size())));
    EXPECT_NE(net::oauth2::pkce::generate().verifier, p.verifier);
}

TEST(OAuth2_Tests, AuthorizationCodeWithPkce) {
    GoAs as;
    if (as.base.empty()) {
        GTEST_SKIP() << "no go";
    }
    for (auto auth : {net::oauth2::client_auth::basic, net::oauth2::client_auth::post}) {
        auto cfg = as.config("web", "web-secret");
        cfg.auth = auth;
        auto p = net::oauth2::pkce::generate();
        auto url = cfg.authorization_url("st-1", p, {{"nonce", "n-1"}});
        EXPECT_NE(text(url).find("code_challenge_method=S256"), std::string::npos);
        EXPECT_NE(text(url).find("scope=read+write"), std::string::npos);
        auto [code, state] = as.authorize(url);
        ASSERT_FALSE(code.empty());
        EXPECT_EQ(state, "st-1");
        auto t = cfg.exchange(sgcl::string(code), p);
        ASSERT_TRUE(t) << text(t.error().message());
        EXPECT_FALSE(t->access_token.empty());
        EXPECT_FALSE(t->refresh_token.empty());
        EXPECT_EQ(t->token_type, "Bearer");
        EXPECT_EQ(t->scope, "read write");
        EXPECT_TRUE(t->valid());
        ASSERT_TRUE(t->expiry);
        // the code once only, and a wrong verifier refused
        auto again = cfg.exchange(sgcl::string(code), p);
        ASSERT_FALSE(again);
        EXPECT_EQ(again.error().code(), "invalid_grant");
        EXPECT_EQ(again.error().status(), 400);
        auto [code2, state2] = as.authorize(cfg.authorization_url("st-2", p));
        auto wrong = cfg.exchange(sgcl::string(code2), net::oauth2::pkce::generate());
        ASSERT_FALSE(wrong);
        EXPECT_EQ(text(wrong.error().message()), "invalid_grant: PKCE verification failed");
    }
    // a public client, PKCE required
    auto spa = as.config("spa", "");
    spa.auth = net::oauth2::client_auth::none;
    auto p = net::oauth2::pkce::generate();
    auto [code, state] = as.authorize(spa.authorization_url("s", p));
    auto t = spa.exchange(sgcl::string(code), p);
    ASSERT_TRUE(t) << text(t.error().message());
    // a wrong secret: invalid_client, 401
    auto bad = as.config("web", "nope");
    auto refused = bad.client_credentials();
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), "invalid_client");
    EXPECT_EQ(refused.error().status(), 401);
}

TEST(OAuth2_Tests, CredentialsRefreshRevokeIntrospect) {
    GoAs as;
    if (as.base.empty()) {
        GTEST_SKIP() << "no go";
    }
    auto cfg = as.config("web", "web-secret");
    auto cc = cfg.client_credentials();
    ASSERT_TRUE(cc) << text(cc.error().message());
    EXPECT_TRUE(cc->refresh_token.empty());
    auto p = net::oauth2::pkce::generate();
    auto [code, st] = as.authorize(cfg.authorization_url("s", p));
    auto t = cfg.exchange(sgcl::string(code), p);
    ASSERT_TRUE(t);
    auto r = cfg.refresh(*t);
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_FALSE(r->access_token == t->access_token);
    EXPECT_FALSE(r->refresh_token == t->refresh_token);   // rotated
    auto old = cfg.refresh(*t);
    ASSERT_FALSE(old);
    EXPECT_EQ(old.error().code(), "invalid_grant");
    auto info = cfg.introspect(r->access_token.as_string_view());
    ASSERT_TRUE(info) << text(info.error().message());
    EXPECT_TRUE(info->active);
    EXPECT_EQ(info->client_id, "web");
    EXPECT_EQ(info->subject, "ann");
    ASSERT_EQ(info->audience.size(), 2u);
    EXPECT_TRUE(info->expiry);
    ASSERT_TRUE(cfg.revoke(r->access_token.as_string_view(), "access_token"));
    auto gone = cfg.introspect(r->access_token.as_string_view());
    ASSERT_TRUE(gone);
    EXPECT_FALSE(gone->active);
    net::oauth2::token none;
    auto norefresh = cfg.refresh(none);
    ASSERT_FALSE(norefresh);
    EXPECT_EQ(norefresh.error().code(), "invalid_grant");
    // no endpoint: the transport's error
    auto noend = cfg;
    noend.endpoints.revocation = "";
    auto e = noend.revoke("x");
    ASSERT_FALSE(e);
    EXPECT_TRUE(e.error().transport());
    // nothing listening
    auto dead = cfg;
    dead.endpoints.token = "http://127.0.0.1:1/token";
    auto d = dead.client_credentials();
    ASSERT_FALSE(d);
    EXPECT_TRUE(d.error().transport());
}

TEST(OAuth2_Tests, DeviceFlow) {
    GoAs as;
    if (as.base.empty()) {
        GTEST_SKIP() << "no go";
    }
    auto cfg = as.config("web", "web-secret");
    auto d = cfg.device_authorize();
    ASSERT_TRUE(d) << text(d.error().message());
    EXPECT_EQ(d->user_code, "WDJB-MJHT");
    EXPECT_EQ(d->interval, duration(std::chrono::seconds(1)));
    auto t = cfg.device_token(*d);   // pending twice, then the token
    ASSERT_TRUE(t) << text(t.error().message());
    EXPECT_FALSE(t->access_token.empty());
    auto deny = cfg;
    deny.scopes = {sgcl::string("deny")};
    auto dd = deny.device_authorize();
    ASSERT_TRUE(dd);
    auto denied = deny.device_token(*dd);
    ASSERT_FALSE(denied);
    EXPECT_EQ(denied.error().code(), "access_denied");
    auto ds = cfg.device_authorize();
    ASSERT_TRUE(ds);
    async::stop_source stop;
    stop.request_stop();
    auto stopped = cfg.device_token(*ds, stop.token());
    ASSERT_FALSE(stopped);
    ASSERT_TRUE(stopped.error().transport());
    EXPECT_EQ(stopped.error().transport()->code(), std::errc::operation_canceled);
}

TEST(OAuth2_Tests, TheSourceAndItsClient) {
    GoAs as;
    if (as.base.empty()) {
        GTEST_SKIP() << "no go";
    }
    auto cfg = as.config("short", "short-secret");   // tokens of 12 s: expired to the client after 2 s
    auto p = net::oauth2::pkce::generate();
    auto [code, st] = as.authorize(cfg.authorization_url("s", p));
    auto t = cfg.exchange(sgcl::string(code), p);
    ASSERT_TRUE(t);
    auto source = cfg.source(*t);
    auto web = source.client();
    auto first = web.get(sgcl::string(as.base + "/api"));
    ASSERT_TRUE(first);
    EXPECT_EQ(*first->text(), "data for short");
    // many tasks at once after the token expired: one refresh, the same new token
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    vector<async::task<expected<net::oauth2::token, net::oauth2::error>>> all;
    for (int i : range(8)) {
        (void)i;
        all.push_back(async::spawn(source.async_token()));
    }
    crypto::secret_text seen;
    for (auto& task : all) {
        auto got = task.wait();
        ASSERT_TRUE(got) << text(got.error().message());
        if (seen.empty()) {
            seen = got->access_token.clone();
        }
        EXPECT_TRUE(got->access_token == seen);
    }
    EXPECT_FALSE(seen == t->access_token);
    auto after = web.get(sgcl::string(as.base + "/api"));
    ASSERT_TRUE(after);
    EXPECT_EQ(after->status(), 200);
    (void)after->text();
    // a token the server forgot (revoked): 401 invalid_token, refreshed and sent again once
    ASSERT_TRUE(cfg.revoke(seen.as_string_view()));
    auto retried = web.get(sgcl::string(as.base + "/api"));
    ASSERT_TRUE(retried);
    EXPECT_EQ(retried->status(), 200);
    (void)retried->text();
    // a source of client credentials
    auto cc = as.config("web", "web-secret").source();
    auto ct = cc.token();
    ASSERT_TRUE(ct);
    EXPECT_FALSE(ct->access_token.empty());
    EXPECT_TRUE(cc.token()->access_token == ct->access_token);   // kept while valid
}

// DESIGN 773: the client's secret and the tokens are crypto::secret_texts.
// Against a server of the library's that records what it sees: the
// client_secret_post form carries the secret escaped (& + and a non-ASCII
// byte), client_secret_basic the escaped id:secret under Basic, a token
// source sends Authorization: Bearer of its secret_text token and refreshes
// it (the refresh form carries the refresh token; the new token replaces the
// old), revoke and introspect send the token given as a view; raw lacks the
// two secrets and keeps the server's own member. The boundaries: an empty
// secret (no client_secret field; "id:" under Basic), a moved-from
// secret_text (empty), the fields' types and the forms' signatures
namespace {
    template<class S>
    constexpr bool async_revoke_takes_a_reference = requires(const net::oauth2::config& c, const S& s) { c.async_revoke(s); };
}

TEST(OAuth2_Tests, SecretsAsSecretText) {
    static_assert(std::is_same_v<decltype(net::oauth2::config::client_secret), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(net::oauth2::token::access_token), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(net::oauth2::token::refresh_token), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(net::oauth2::token::id_token), sgcl::string>);
    static_assert(requires(const net::oauth2::config& c, std::string_view v, crypto::secret_text s) {
        c.revoke(v);
        c.revoke(v, sgcl::string("access_token"));
        c.introspect(v);
        c.async_revoke(std::move(s));
        c.async_introspect(std::move(s));
    });
    static_assert(!async_revoke_takes_a_reference<crypto::secret_text>);   // a copy is spelled: clone(); a literal converts
    static_assert(async_revoke_takes_a_reference<char[5]>);
    struct Seen {
        sgcl::string token_body;        // the last token request's body
        sgcl::string token_auth;        // its Authorization header
        sgcl::string api_auth;          // the last /api request's Authorization
        sgcl::string revoke_body;
        sgcl::string introspect_body;
        int tokens = 0;
    };
    tracked_ptr<Seen> seen = make_tracked<Seen>();
    net::http::server srv;
    srv.route("POST /token", [seen](net::http::request r, net::http::response_writer w) -> async::task<> {
        auto body = co_await r.async_text();
        seen->token_body = body ? *body : sgcl::string("<no body>");
        seen->token_auth = r.header("Authorization");
        const int n = ++seen->tokens;
        w.set_status(200);
        w.write(sgcl::string("{\"access_token\":\"at-" + std::to_string(n) + "\",\"token_type\":\"Bearer\",\"expires_in\":3600,\"refresh_token\":\"rt-" + std::to_string(n)
                             + "\",\"tenant\":\"eu\"}"));
    });
    srv.route("GET /api", [seen](net::http::request r, net::http::response_writer w) {
        seen->api_auth = r.header("Authorization");
        w.write("ok");
    });
    srv.route("POST /revoke", [seen](net::http::request r, net::http::response_writer w) -> async::task<> {
        auto body = co_await r.async_text();
        seen->revoke_body = body ? *body : sgcl::string("<no body>");
        w.set_status(200);
    });
    srv.route("POST /introspect", [seen](net::http::request r, net::http::response_writer w) -> async::task<> {
        auto body = co_await r.async_text();
        seen->introspect_body = body ? *body : sgcl::string("<no body>");
        w.write(R"({"active":true})");
    });
    net::http::test_server ts(srv);
    const std::string base = text(ts.url());
    const sgcl::string secret_text_source("s3cr&t pä+s");   // a string variable: the secret by name
    net::oauth2::config c;
    c.client_id = "cid";
    c.client_secret = crypto::secret_text(secret_text_source.as_string_view());
    c.endpoints.token = sgcl::string(base + "/token");
    c.endpoints.revocation = sgcl::string(base + "/revoke");
    c.endpoints.introspection = sgcl::string(base + "/introspect");
    EXPECT_TRUE(c.client_secret.equals("s3cr&t pä+s"));
    // client_secret_post: the secret escaped into the form, no Authorization
    c.auth = net::oauth2::client_auth::post;
    auto t1 = c.client_credentials();
    ASSERT_TRUE(t1) << text(t1.error().message());
    EXPECT_EQ(text(seen->token_body), "grant_type=client_credentials&client_id=cid&client_secret=s3cr%26t+p%C3%A4%2Bs");
    EXPECT_TRUE(seen->token_auth.empty());
    EXPECT_TRUE(t1->access_token.equals("at-1"));
    EXPECT_TRUE(t1->refresh_token.equals("rt-1"));
    EXPECT_EQ(t1->token_type, "Bearer");
    // raw: the response without its two secrets, the server's own member kept
    EXPECT_FALSE(t1->raw.contains(sgcl::string("access_token")));
    EXPECT_FALSE(t1->raw.contains(sgcl::string("refresh_token")));
    EXPECT_EQ(t1->raw["tenant"].as_string(), "eu");
    EXPECT_EQ(t1->raw["token_type"].as_string(), "Bearer");
    // client_secret_basic: "Basic" of the escaped id and secret, the form without them
    c.auth = net::oauth2::client_auth::basic;
    auto t2 = c.client_credentials();
    ASSERT_TRUE(t2) << text(t2.error().message());
    EXPECT_EQ(text(seen->token_body), "grant_type=client_credentials");
    {
        const std::string auth = text(seen->token_auth);
        ASSERT_EQ(auth.substr(0, 6), "Basic ");
        auto pair = encoding::base64::standard.decode(sgcl::string(auth.substr(6)));
        ASSERT_TRUE(pair);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(pair->data()), pair->size()), "cid:s3cr%26t+p%C3%A4%2Bs");
    }
    // a token source: Bearer of its secret_text token; expired, it is refreshed by the refresh token and replaced
    net::oauth2::token expired = *t1;
    expired.expiry = time::datetime::from_unix(1000, time::zone::utc());
    auto source = c.source(expired);
    auto web = source.client();
    auto res = web.get(sgcl::string(base + "/api"));
    ASSERT_TRUE(res) << text(res.error().message());
    EXPECT_EQ(res->status(), 200);
    (void)res->text();
    EXPECT_EQ(text(seen->token_body), "grant_type=refresh_token&refresh_token=rt-1");
    EXPECT_EQ(text(seen->api_auth), "Bearer at-3");
    auto now = source.token();
    ASSERT_TRUE(now);
    EXPECT_TRUE(now->access_token.equals("at-3"));
    EXPECT_TRUE(now->refresh_token.equals("rt-3"));
    EXPECT_EQ(seen->tokens, 3);   // no second refresh for a valid token
    // revoke and introspect take the token as a view (the secret_text read where it lies)
    ASSERT_TRUE(c.revoke(now->access_token.as_string_view(), "access_token"));
    EXPECT_EQ(text(seen->revoke_body), "token_type_hint=access_token&token=at-3");
    ASSERT_TRUE(c.revoke(now->refresh_token.as_string_view()));
    EXPECT_EQ(text(seen->revoke_body), "token=rt-3");
    auto info = c.introspect(now->access_token.as_string_view());
    ASSERT_TRUE(info);
    EXPECT_TRUE(info->active);
    EXPECT_EQ(text(seen->introspect_body), "token=at-3");
    // the boundaries: an empty secret, a moved-from one
    net::oauth2::config pub = c;
    pub.client_secret.clear();
    EXPECT_TRUE(pub.client_secret.empty());
    pub.auth = net::oauth2::client_auth::post;
    ASSERT_TRUE(pub.client_credentials());
    EXPECT_EQ(text(seen->token_body), "grant_type=client_credentials&client_id=cid");
    pub.auth = net::oauth2::client_auth::basic;
    ASSERT_TRUE(pub.client_credentials());
    {
        const std::string auth = text(seen->token_auth);
        auto pair = encoding::base64::standard.decode(sgcl::string(auth.substr(6)));
        ASSERT_TRUE(pair);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(pair->data()), pair->size()), "cid:");
    }
    crypto::secret_text moved_from("moved");
    crypto::secret_text taken = std::move(moved_from);
    pub.client_secret = std::move(moved_from);   // empty: as no secret
    pub.auth = net::oauth2::client_auth::post;
    ASSERT_TRUE(pub.client_credentials());
    EXPECT_EQ(text(seen->token_body), "grant_type=client_credentials&client_id=cid");
    EXPECT_TRUE(taken.equals("moved"));
    // a config copied copies its secret with itself, each its own
    net::oauth2::config copy = c;
    EXPECT_TRUE(copy.client_secret == c.client_secret);
    copy.client_secret.clear();
    EXPECT_TRUE(c.client_secret.equals("s3cr&t pä+s"));
}

// DESIGN 408: the boundaries, against a server of the library's answering
// what an authorization server should not (or may): a body that is not
// JSON, a JSON that is not an object, a token without access_token, a
// status without an OAuth error, a device answer without its codes; an
// empty revocation, an inactive token, an audience as one string; a
// refresh answered without a refresh token; a failed refresh through the
// token source and its client; the device's codes already expired; the
// authorization URL of an endpoint with a query; the values alone.
TEST(OAuth2_Tests, Boundaries) {
    net::http::server srv;
    auto answer = [&srv](const char* path, int status, const char* body) {
        sgcl::string b = body;
        srv.route(sgcl::string("POST ") + path, [status, b](net::http::request, net::http::response_writer w) {
            w.set_status(status);
            w.write(b);
        });
    };
    answer("/notjson", 200, "hello");
    answer("/array", 200, "[1, 2]");
    answer("/noaccess", 200, R"({"token_type":"Bearer"})");
    answer("/plain500", 500, "oops");
    answer("/denied", 400, R"({"error":"invalid_scope","error_description":"no admin","error_uri":"https://as/e"})");
    answer("/device_incomplete", 200, R"({"device_code":"d"})");
    answer("/device_zero", 200, R"({"device_code":"d","user_code":"U","verification_uri":"https://as/d","interval":0})");
    answer("/revoke", 200, "");
    answer("/inactive", 200, R"({"active":false})");
    answer("/aud", 200, R"({"active":true,"aud":"api","exp":"soon"})");
    answer("/rotate_none", 200, R"({"access_token":"at-2"})");
    net::http::test_server ts(srv);
    std::string base = text(ts.url());
    auto at = [&](const char* path) {
        net::oauth2::config c;
        c.client_id = "c";
        c.client_secret = "s";
        c.endpoints.token = sgcl::string(base + path);
        c.endpoints.device_authorization = sgcl::string(base + path);
        c.endpoints.revocation = sgcl::string(base + path);
        c.endpoints.introspection = sgcl::string(base + path);
        return c;
    };
    auto notjson = at("/notjson").client_credentials();
    ASSERT_FALSE(notjson);
    ASSERT_TRUE(notjson.error().transport());
    EXPECT_EQ(notjson.error().transport()->code(), net::errc::malformed_response);
    EXPECT_TRUE(notjson.error().code().empty());
    auto array = at("/array").client_credentials();
    ASSERT_FALSE(array);
    EXPECT_TRUE(array.error().transport());
    auto noaccess = at("/noaccess").client_credentials();
    ASSERT_FALSE(noaccess);
    EXPECT_EQ(noaccess.error().code(), "invalid_response");
    auto plain = at("/plain500").client_credentials();
    ASSERT_FALSE(plain);
    EXPECT_EQ(plain.error().code(), "http_status");
    EXPECT_EQ(plain.error().status(), 500);
    EXPECT_EQ(text(plain.error().message()), "http_status: 500");
    auto denied = at("/denied").client_credentials();
    ASSERT_FALSE(denied);
    EXPECT_EQ(denied.error().code(), "invalid_scope");
    EXPECT_EQ(denied.error().description(), "no admin");
    EXPECT_EQ(denied.error().uri(), "https://as/e");
    EXPECT_EQ(denied.error().status(), 400);
    EXPECT_FALSE(denied.error().transport());
    auto incomplete = at("/device_incomplete").device_authorize();
    ASSERT_FALSE(incomplete);
    EXPECT_EQ(incomplete.error().code(), "invalid_response");
    const int64_t before = time::now().unix_milli();
    auto zero = at("/device_zero").device_authorize();
    const int64_t after = time::now().unix_milli();
    ASSERT_TRUE(zero);
    EXPECT_EQ(zero->interval, duration(std::chrono::seconds(5)));   // 0 is no interval: the RFC's default
    // no expires_in: ten minutes from the answer, which came within the call
    // (it was read against a later now with 10 s to spare, which a loaded
    // machine could use up); a second either way for a time kept in seconds
    EXPECT_GE(zero->expiry.unix_milli(), before + 600000 - 1000);
    EXPECT_LE(zero->expiry.unix_milli(), after + 600000 + 1000);
    EXPECT_TRUE(at("/revoke").revoke("t"));
    auto inactive = at("/inactive").introspect("t");
    ASSERT_TRUE(inactive);
    EXPECT_FALSE(inactive->active);
    EXPECT_TRUE(inactive->audience.empty());
    EXPECT_FALSE(inactive->expiry);
    auto aud = at("/aud").introspect("t");
    ASSERT_TRUE(aud);
    ASSERT_EQ(aud->audience.size(), 1u);
    EXPECT_EQ(aud->audience[0], "api");
    EXPECT_FALSE(aud->expiry);   // "soon" is not a time
    net::oauth2::token old;
    old.access_token = "at-1";
    old.refresh_token = "rt-1";
    auto kept = at("/rotate_none").refresh(old);
    ASSERT_TRUE(kept);
    EXPECT_TRUE(kept->access_token.equals("at-2"));
    EXPECT_TRUE(kept->refresh_token.equals("rt-1"));
    EXPECT_FALSE(kept->expiry);
    EXPECT_TRUE(kept->valid());

    // a failed refresh: the source's error, the client's io::error, and a second try
    net::oauth2::token expired;
    expired.access_token = "at-0";
    expired.refresh_token = "rt-0";
    expired.expiry = time::datetime::from_unix(1000, time::zone::utc());
    auto source = at("/denied").source(expired);
    auto failed = source.token();
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code(), "invalid_scope");
    auto web = source.client();
    auto refused = web.get(sgcl::string(base + "/anything"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::permission_denied);
    EXPECT_NE(text(refused.error().message()).find("invalid_scope"), std::string::npos);
    EXPECT_FALSE(source.token());

    // the device's codes already expired: expired_token, nothing sent
    net::oauth2::device_authorization gone;
    gone.device_code = "d";
    gone.expiry = time::datetime::from_unix(1000, time::zone::utc());
    auto late = at("/rotate_none").device_token(gone);
    ASSERT_FALSE(late);
    EXPECT_EQ(late.error().code(), "expired_token");

    // the authorization URL: an endpoint with a query, the extra parameters in their order, no PKCE
    net::oauth2::config c;
    c.client_id = "a b";
    c.endpoints.authorization = "https://as/authorize?tenant=x";
    auto url = c.authorization_url("s&t", {}, {{sgcl::string("prompt"), sgcl::string("consent")}, {sgcl::string("nonce"), sgcl::string("n")}});
    EXPECT_EQ(text(url), "https://as/authorize?tenant=x&response_type=code&client_id=a+b&state=s%26t&prompt=consent&nonce=n");

    // the values alone
    net::oauth2::token none;
    EXPECT_FALSE(none.valid());
    none.access_token = "x";
    EXPECT_TRUE(none.valid());
    none.expiry = time::datetime::from_unix_milli(time::now().unix_milli() + 9000, time::zone::utc());
    EXPECT_FALSE(none.valid());   // within the margin of 10 s
    none.expiry = time::datetime::from_unix_milli(time::now().unix_milli() + 11000, time::zone::utc());
    EXPECT_TRUE(none.valid());
    net::oauth2::error empty;
    EXPECT_TRUE(empty.code().empty());
    EXPECT_TRUE(empty.message().empty());
    EXPECT_EQ(empty.status(), 0);
    EXPECT_EQ(text(net::oauth2::error("slow_down", "").message()), "slow_down");
    net::oauth2::config noend;
    auto nothing = noend.client_credentials();
    ASSERT_FALSE(nothing);
    ASSERT_TRUE(nothing.error().transport());
    EXPECT_EQ(nothing.error().transport()->code(), std::errc::invalid_argument);
}

// token_source::refresh (RULES 4 "Waiting": the thread's form beside
// async_refresh, which had no test at all; the module review's D6): the
// token refreshed whatever its expiry; a source without endpoints, and a
// refresh that fails half way (the server's answer cut inside its body),
// fail and leave the token held as it was
TEST(OAuth2_Tests, TheSourcesRefresh) {
    net::http::server srv;
    srv.route("POST /rotate", [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "application/json");
        w.write(R"({"access_token":"at-2","token_type":"Bearer","expires_in":3600})");
    });
    srv.route("POST /cut", [](net::http::request, net::http::response_writer w) -> async::task<> {
        auto taken = w.hijack();
        if (taken) {
            (void)co_await taken->first.async_write(
                sgcl::string("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 200\r\n\r\n{\"access_token\":\"at-"));
            (void)taken->first.close();
        }
    });
    net::http::test_server ts(srv);
    const std::string base = text(ts.url());
    auto at = [&](const std::string& path) {
        net::oauth2::config c;
        c.client_id = "c";
        c.client_secret = "s";
        if (!path.empty()) {
            c.endpoints.token = sgcl::string(base + path);
        }
        return c;
    };
    net::oauth2::token valid;
    valid.access_token = "at-1";
    valid.refresh_token = "rt-1";
    valid.expiry = time::now() + std::chrono::hours(1);

    // refreshed though valid: the new token, then held
    auto source = at("/rotate").source(valid);
    auto fresh = source.refresh();
    ASSERT_TRUE(fresh) << text(fresh.error().message());
    EXPECT_TRUE(fresh->access_token.equals("at-2"));
    EXPECT_TRUE(fresh->refresh_token.equals("rt-1"));   // none sent: the old one kept
    EXPECT_TRUE(source.token()->access_token.equals("at-2"));
    auto again = source.async_refresh().wait();
    ASSERT_TRUE(again);
    EXPECT_TRUE(again->access_token.equals("at-2"));

    // no endpoints: the refresh fails, the token held stays
    auto none = at("").source(valid);
    auto failed = none.refresh();
    ASSERT_FALSE(failed);
    EXPECT_FALSE(none.async_refresh().wait());
    auto held = none.token();
    ASSERT_TRUE(held);
    EXPECT_TRUE(held->access_token.equals("at-1"));

    // the answer cut inside its body: a transport error, the token held stays
    auto cut = at("/cut").source(valid);
    auto broken = cut.refresh();
    ASSERT_FALSE(broken);
    EXPECT_TRUE(broken.error().transport());
    auto still = cut.token();
    ASSERT_TRUE(still);
    EXPECT_TRUE(still->access_token.equals("at-1"));

    // a source of client credentials refreshes by a new grant
    auto cc = at("/rotate").source();
    auto granted = cc.refresh();
    ASSERT_TRUE(granted);
    EXPECT_TRUE(granted->access_token.equals("at-2"));
    ts.close();
}
