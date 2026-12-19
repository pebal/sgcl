//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::oidc: against the Go server (go_oauth/main.go) — discovery, the
// authorization code grant with "openid" and a nonce, the ID token it
// signs with ES256 verified, a wrong nonce and a wrong client refused,
// userinfo with its subject — and against a provider of the library's whose
// tokens the test signs with crypto::jose: a rotated key fetched again (at
// most once a minute), an expired token, a token of another issuer, several
// audiences without azp, a token without iat, "none", discovery naming
// another issuer or no jwks_uri, request_secrets.
#include <tests/net/oauth2/go_as.h>
#include <sgcl/net/oidc.h>
#include <sgcl/crypto/jose.h>

#include <atomic>
#include <string>

using namespace sgcl;
using oauth2_test::GoAs;
using oauth2_test::text;

TEST(Oidc_Tests, AgainstGo) {
    GoAs as;
    if (as.base.empty()) {
        GTEST_SKIP() << "no go";
    }
    auto p = net::oidc::provider::discover(sgcl::string(as.base));
    ASSERT_TRUE(p) << text(p.error().message());
    EXPECT_EQ(text(p->issuer()), as.base);
    EXPECT_EQ(text(p->endpoints().token), as.base + "/token");
    EXPECT_EQ(p->metadata()["code_challenge_methods_supported"][0].as_string(), "S256");
    auto cfg = p->config("web", "web-secret", "http://127.0.0.1:1/callback", {sgcl::string("email")});
    ASSERT_EQ(cfg.scopes.size(), 2u);
    EXPECT_EQ(cfg.scopes[0], "openid");
    auto secrets = net::oidc::request_secrets::generate();
    auto pk = net::oauth2::pkce::generate();
    auto [code, state] = as.authorize(cfg.authorization_url(secrets.state, pk, {{sgcl::string("nonce"), secrets.nonce}}));
    ASSERT_FALSE(code.empty());
    EXPECT_EQ(state, text(secrets.state));
    auto t = cfg.exchange(sgcl::string(code), pk);
    ASSERT_TRUE(t) << text(t.error().message());
    ASSERT_FALSE(t->id_token.empty());
    auto id = p->verify(t->id_token, {.client_id = "web", .nonce = secrets.nonce});
    ASSERT_TRUE(id) << text(id.error().message());
    EXPECT_EQ(id->subject, "ann");
    EXPECT_EQ(text(id->issuer), as.base);
    ASSERT_EQ(id->audience.size(), 1u);
    EXPECT_EQ(id->audience[0], "web");
    EXPECT_EQ(id->nonce, secrets.nonce);
    EXPECT_EQ(id->claims["email"].as_string(), "ann@example.org");
    EXPECT_GT(id->expiry.unix_seconds(), id->issued_at.unix_seconds());
    auto wrong_nonce = p->verify(t->id_token, {.client_id = "web", .nonce = "other"});
    ASSERT_FALSE(wrong_nonce);
    EXPECT_EQ(wrong_nonce.error().code(), "invalid_id_token");
    auto wrong_client = p->verify(t->id_token, {.client_id = "spa"});
    ASSERT_FALSE(wrong_client);
    EXPECT_EQ(wrong_client.error().code(), "invalid_id_token");
    std::string tampered = text(t->id_token);
    tampered[tampered.size() / 2] = tampered[tampered.size() / 2] == 'A' ? 'B' : 'A';
    EXPECT_FALSE(p->verify(sgcl::string(tampered), {.client_id = "web"}));
    auto info = p->userinfo(*t, id->subject);
    ASSERT_TRUE(info) << text(info.error().message());
    EXPECT_EQ((*info)["name"].as_string(), "Ann Example");
    auto other = p->userinfo(*t, "bob");
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().code(), "invalid_userinfo");
    net::oauth2::token bad;
    bad.access_token = "nope";
    auto refused = p->userinfo(bad, id->subject);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().status(), 401);
}

namespace jose = sgcl::crypto::jose;

TEST(Oidc_Tests, Boundaries) {
    net::http::server srv;
    sgcl::string jwks;
    sgcl::string issuer;
    std::atomic<int> fetched{0};
    bool with_jwks = true;
    bool other_issuer = false;
    sgcl::string* jwks_p = &jwks;
    sgcl::string* issuer_p = &issuer;
    std::atomic<int>* fetched_p = &fetched;
    bool* with_p = &with_jwks;
    bool* other_p = &other_issuer;
    srv.route("GET /.well-known/openid-configuration", [=](net::http::request, net::http::response_writer w) {
        std::string m = "{\"issuer\":\"" + text(*other_p ? sgcl::string("https://elsewhere") : *issuer_p) + "\"";
        if (*with_p) {
            m += ",\"jwks_uri\":\"" + text(*issuer_p) + "/keys\"";
        }
        m += ",\"token_endpoint\":\"" + text(*issuer_p) + "/token\"}";
        w.write(sgcl::string(m));
    });
    srv.route("GET /keys", [=](net::http::request, net::http::response_writer w) {
        ++*fetched_p;
        w.write(*jwks_p);
    });
    net::http::test_server ts(srv);
    issuer = ts.url();

    auto k1 = jose::jwk::generate(jose::algorithm::es256, {.kid = "k1"});
    auto k2 = jose::jwk::generate(jose::algorithm::es256, {.kid = "k2"});
    jwks = jose::jwk_set{k1.public_key()}.to_json();
    auto claims = [&](int64_t exp_in, bool iat = true) {
        auto c = encoding::json::object({{"iss", issuer}, {"sub", "ann"}, {"aud", "web"}, {"exp", time::now().unix_seconds() + exp_in}});
        return iat ? c.set("iat", time::now().unix_seconds()) : c;
    };
    auto p = net::oidc::provider::discover(issuer);
    ASSERT_TRUE(p) << text(p.error().message());
    EXPECT_EQ(fetched.load(), 0);   // the keys when first needed
    auto good = jose::jwt::sign(claims(3600), k1);
    ASSERT_TRUE(p->verify(good, {.client_id = "web"}));
    EXPECT_EQ(fetched.load(), 1);
    ASSERT_TRUE(p->verify(good, {.client_id = "web"}));
    EXPECT_EQ(fetched.load(), 1);   // kept
    // a token of a key the set lacks: fetched again only after a minute
    jwks = jose::jwk_set{k1.public_key(), k2.public_key()}.to_json();
    auto rotated = jose::jwt::sign(claims(3600), k2);
    EXPECT_FALSE(p->verify(rotated, {.client_id = "web"}));
    EXPECT_EQ(fetched.load(), 1);
    // a fresh provider fetches at once and takes it
    auto q = net::oidc::provider::discover(issuer);
    ASSERT_TRUE(q);
    EXPECT_TRUE(q->verify(rotated, {.client_id = "web"}));
    // the claims
    auto expired = q->verify(jose::jwt::sign(claims(-3600), k1), {.client_id = "web"});
    ASSERT_FALSE(expired);
    EXPECT_EQ(expired.error().code(), "invalid_id_token");
    EXPECT_TRUE(q->verify(jose::jwt::sign(claims(-30), k1), {.client_id = "web"}));   // within the minute of leeway
    EXPECT_FALSE(q->verify(jose::jwt::sign(claims(-30), k1), {.client_id = "web", .leeway = std::chrono::seconds(5)}));
    EXPECT_FALSE(q->verify(jose::jwt::sign(claims(3600, false), k1), {.client_id = "web"}));   // no iat
    auto foreign = claims(3600);
    foreign = foreign.set("iss", "https://elsewhere");
    EXPECT_FALSE(q->verify(jose::jwt::sign(foreign, k1), {.client_id = "web"}));
    auto many = claims(3600);
    many = many.set("aud", encoding::json::array({"web", "api"}));
    EXPECT_FALSE(q->verify(jose::jwt::sign(many, k1), {.client_id = "web"}));   // several audiences, no azp
    many = many.set("azp", "web");
    EXPECT_TRUE(q->verify(jose::jwt::sign(many, k1), {.client_id = "web"}));
    many = many.set("azp", "api");
    EXPECT_FALSE(q->verify(jose::jwt::sign(many, k1), {.client_id = "web"}));
    auto nosub = claims(3600);
    nosub = nosub.erase("sub");
    EXPECT_FALSE(q->verify(jose::jwt::sign(nosub, k1), {.client_id = "web"}));
    // "none" and what is not a token
    EXPECT_FALSE(q->verify("eyJhbGciOiJub25lIn0.eyJzdWIiOiJhbm4ifQ.", {.client_id = "web"}));
    EXPECT_FALSE(q->verify("", {.client_id = "web"}));
    EXPECT_FALSE(q->verify("a.b.c", {.client_id = "web"}));
    // a nonce asked for and absent
    EXPECT_FALSE(q->verify(good, {.client_id = "web", .nonce = "n"}));
    // discovery: another issuer, no jwks_uri, nothing listening
    other_issuer = true;
    auto elsewhere = net::oidc::provider::discover(issuer);
    ASSERT_FALSE(elsewhere);
    EXPECT_EQ(elsewhere.error().code(), "invalid_issuer");
    other_issuer = false;
    with_jwks = false;
    auto nokeys = net::oidc::provider::discover(issuer);
    ASSERT_FALSE(nokeys);
    EXPECT_EQ(nokeys.error().code(), "invalid_metadata");
    EXPECT_TRUE(net::oidc::provider::discover("http://127.0.0.1:1").error().transport());
    // a key set that does not parse: the verification's error
    with_jwks = true;
    jwks = "not json";
    auto broken = net::oidc::provider::discover(issuer);
    ASSERT_TRUE(broken);
    auto v = broken->verify(good, {.client_id = "web"});
    ASSERT_FALSE(v);
    EXPECT_EQ(v.error().code(), "invalid_jwks");
    EXPECT_FALSE(broken->userinfo(net::oauth2::token(), "ann").error().transport() == nullopt);   // no userinfo endpoint
    // the request's secrets
    auto a = net::oidc::request_secrets::generate();
    auto b = net::oidc::request_secrets::generate();
    EXPECT_EQ(a.state.size(), 22u);
    EXPECT_EQ(a.nonce.size(), 22u);
    EXPECT_NE(a.state, b.state);
    EXPECT_NE(a.state, a.nonce);
    ts.close();
}

// config_fields: the four by name give the config of the positional form;
// each field left out its default; braces without names keep the order
TEST(Oidc_Tests, ConfigFields) {
    net::http::server srv;
    sgcl::string issuer;
    sgcl::string* issuer_p = &issuer;
    srv.route("GET /.well-known/openid-configuration", [=](net::http::request, net::http::response_writer w) {
        w.write(sgcl::string("{\"issuer\":\"" + text(*issuer_p) + "\",\"jwks_uri\":\"" + text(*issuer_p) + "/keys\",\"token_endpoint\":\"" +
                             text(*issuer_p) + "/token\",\"authorization_endpoint\":\"" + text(*issuer_p) + "/authorize\"}"));
    });
    net::http::test_server ts(srv);
    issuer = ts.url();
    auto p = net::oidc::provider::discover(issuer);
    ASSERT_TRUE(p) << text(p.error().message());
    auto same = [](const net::oauth2::config& a, const net::oauth2::config& b) {
        EXPECT_EQ(a.client_id, b.client_id);
        EXPECT_TRUE(a.client_secret == b.client_secret);   // secret_texts, compared in constant time
        EXPECT_EQ(a.redirect_url, b.redirect_url);
        ASSERT_EQ(a.scopes.size(), b.scopes.size());
        for (size_t i = 0; i < a.scopes.size(); ++i) {
            EXPECT_EQ(a.scopes[i], b.scopes[i]);
        }
        EXPECT_EQ(a.endpoints.token, b.endpoints.token);
        EXPECT_EQ(a.endpoints.authorization, b.endpoints.authorization);
    };
    // every field
    auto named = p->config({.client_id = "web", .client_secret = "s3cret", .redirect_url = "http://127.0.0.1:1/cb",
                            .scopes = {"email", "openid", "profile"}});
    EXPECT_EQ(named.client_id, "web");
    EXPECT_TRUE(named.client_secret.equals("s3cret"));
    EXPECT_EQ(named.redirect_url, "http://127.0.0.1:1/cb");
    ASSERT_EQ(named.scopes.size(), 3u);   // "openid" first and once
    EXPECT_EQ(named.scopes[0], "openid");
    EXPECT_EQ(named.scopes[1], "email");
    EXPECT_EQ(named.scopes[2], "profile");
    EXPECT_EQ(named.endpoints.token, issuer + "/token");
    same(named, p->config("web", "s3cret", "http://127.0.0.1:1/cb", {sgcl::string("email"), sgcl::string("openid"), sgcl::string("profile")}));
    // the id alone: a public client, no redirect, "openid" only
    auto public_client = p->config({.client_id = "spa"});
    EXPECT_TRUE(public_client.client_secret.empty());
    EXPECT_EQ(public_client.redirect_url, "");
    ASSERT_EQ(public_client.scopes.size(), 1u);
    same(public_client, p->config("spa", "", ""));
    // nothing set
    net::oidc::provider::config_fields none;
    auto empty = p->config(none);
    EXPECT_EQ(empty.client_id, "");
    same(empty, p->config("", "", ""));
    // braces without names: the order of the positional form
    same(p->config({"web", "s3cret", "http://127.0.0.1:1/cb"}), p->config("web", "s3cret", "http://127.0.0.1:1/cb"));
    // set one after another, the struct's own copy kept by the config
    net::oidc::provider::config_fields f;
    f.client_id = "web";
    f.redirect_url = "http://127.0.0.1:1/cb";
    auto from_variable = p->config(f);
    f.client_id = "changed";
    EXPECT_EQ(from_variable.client_id, "web");
    // the declaration order is the positional order
    static_assert(std::is_aggregate_v<net::oidc::provider::config_fields>);
    net::oidc::provider::config_fields positional{"a", "b", "c", {"d"}};
    EXPECT_EQ(positional.client_id, "a");
    EXPECT_TRUE(positional.client_secret.equals("b"));
    EXPECT_EQ(positional.redirect_url, "c");
    EXPECT_EQ(positional.scopes[0], "d");
    // DESIGN 773: the secret is a crypto::secret_text; the positional form takes it as a view (a literal, a
    // string's view, a secret_text's); the fields struct copies it with itself
    static_assert(std::is_same_v<decltype(net::oidc::provider::config_fields::client_secret), crypto::secret_text>);
    static_assert(requires(const net::oidc::provider& pr, std::string_view v, const sgcl::string& s) { pr.config(s, v, s); });
    const sgcl::string from_string("from-a-string");
    auto by_view = p->config("web", from_string.as_string_view(), "http://127.0.0.1:1/cb");
    EXPECT_TRUE(by_view.client_secret.equals("from-a-string"));
    // DESIGN 773 (O1): the pair RULES 3.17 gives a method that keeps a secret — the view form and a
    // crypto::secret_text, the latter a template of that one type, so that a literal, a const char* and a string
    // still take the view form and config("id", "secret", url) is not ambiguous
    static_assert(requires(const net::oidc::provider& pr, const sgcl::string& s) { pr.config(s, "a-literal", s); });
    static_assert(requires(const net::oidc::provider& pr, const sgcl::string& s, const char* c) { pr.config(s, c, s); });
    static_assert(requires(const net::oidc::provider& pr, const sgcl::string& s) { pr.config(s, s, s); });
    static_assert(requires(const net::oidc::provider& pr, const sgcl::string& s, const crypto::secret_text& t) { pr.config(s, t, s); });
    static_assert(requires(const net::oidc::provider& pr, const sgcl::string& s) { pr.config(s, crypto::secret_text("t"), s); });
    static_assert(requires(const net::oidc::provider& pr) { pr.config("id", "secret", "http://127.0.0.1:1/cb"); });
    const crypto::secret_text kept("s3cr&t p\xc3\xa4+s");
    auto by_secret = p->config("web", kept, "http://127.0.0.1:1/cb", {sgcl::string("email")});
    EXPECT_TRUE(by_secret.client_secret == kept);   // copied, the source kept
    EXPECT_TRUE(kept.equals("s3cr&t p\xc3\xa4+s"));
    same(by_secret, p->config("web", kept.as_string_view(), "http://127.0.0.1:1/cb", {sgcl::string("email")}));
    const crypto::secret_text moved_from = [] {
        crypto::secret_text t("gone");
        crypto::secret_text taken(std::move(t));
        return crypto::secret_text(t);   // the moved-from source: empty
    }();
    EXPECT_TRUE(p->config("spa", moved_from, "").client_secret.empty());
    net::oidc::provider::config_fields with_secret{.client_id = "web", .client_secret = "s3cret"};
    net::oidc::provider::config_fields copied = with_secret;
    EXPECT_TRUE(copied.client_secret == with_secret.client_secret);
    EXPECT_TRUE(p->config(copied).client_secret.equals("s3cret"));
    EXPECT_TRUE(p->config({.client_id = "web", .client_secret = crypto::secret_text()}).client_secret.empty());
}

// The audit's finding net-mail-cloud 15 (DESIGN 540): userinfo needs the ID
// token's subject (Core §5.3.2: the sub MUST match); an empty one is
// invalid_argument and the endpoint is not asked
TEST(OidcAudit, UserinfoNeedsTheSubject) {
    net::http::server srv;
    sgcl::string issuer;
    sgcl::string* issuer_p = &issuer;
    tracked_ptr asked = make_tracked<std::atomic<int>>(0);
    srv.route("GET /.well-known/openid-configuration", [=](net::http::request, net::http::response_writer w) {
        w.write(sgcl::string("{\"issuer\":\"" + text(*issuer_p) + "\",\"jwks_uri\":\"" + text(*issuer_p) + "/keys\",\"userinfo_endpoint\":\"" +
                             text(*issuer_p) + "/userinfo\"}"));
    });
    srv.route("GET /userinfo", [asked](net::http::request, net::http::response_writer w) {
        ++*asked;
        w.write("{\"sub\":\"ann\",\"name\":\"Ann\"}");
    });
    net::http::test_server ts(srv);
    issuer = ts.url();
    auto p = net::oidc::provider::discover(issuer);
    ASSERT_TRUE(p) << text(p.error().message());
    net::oauth2::token t;
    t.access_token = "at";
    auto none = p->userinfo(t, "");
    ASSERT_FALSE(none);
    ASSERT_TRUE(none.error().transport());
    EXPECT_EQ(none.error().transport()->code(), std::errc::invalid_argument);
    EXPECT_EQ(asked->load(), 0);
    EXPECT_FALSE(p->async_userinfo(t, "").wait());
    EXPECT_EQ(asked->load(), 0);
    auto other = p->userinfo(t, "bob");
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().code(), "invalid_userinfo");
    auto ann = p->userinfo(t, "ann");
    ASSERT_TRUE(ann) << text(ann.error().message());
    EXPECT_EQ((*ann)["name"].as_string(), "Ann");
}
