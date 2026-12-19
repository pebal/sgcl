//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// close() of oauth2::token_source, oidc::provider and oidc::bearer_auth
// (DESIGN 1351): the secrets they hold zeroed, the HTTP client a provider
// made closed whole and one the program gave left open with its idle
// connections closed; what is asked after it answers io::errc::closed (a
// token, a verify, userinfo) or is refused 401 invalid_token (a request the
// middleware checks). On the old code none of them had close(): the
// old-code run drops the call, and what is asked after it is answered.
// A key fetch in flight at the provider's close() stores nothing that
// stays, and a bearer_auth over a closed provider refuses whatever the key
// word holds (fix round 1; the old code is the package's c252b9c30).
#include <tests/types.h>
#include <sgcl/async/async.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <src/net/http/client_state.h>
#include <src/net/oidc/oidc_state.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;
    namespace jose = sgcl::crypto::jose;

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    size_t idle_of(const http::client& c) {
        http::detail::Pool& p = *http::detail::ClientAccess::pool(c);
        std::lock_guard<std::mutex> g(p.lock);
        size_t n = 0;
        for (auto& [k, list] : p.idle) {
            n += list.size();
        }
        return n;
    }

    // An authorization server and an OpenID provider of one key: discovery,
    // the key set, a token endpoint, userinfo and introspection
    struct Provider {
        jose::jwk key = jose::jwk::generate(jose::algorithm::es256, {.kid = "k1"});
        tracked_ptr<string> issuer = make_tracked<string>();
        tracked_ptr<std::atomic<int>> tokens = make_tracked<std::atomic<int>>(0);
        tracked_ptr<std::atomic<int>> introspected = make_tracked<std::atomic<int>>(0);
        optional<http::test_server> ts;

        Provider() {
            http::server srv;
            tracked_ptr<string> iss = issuer;
            string jwks = jose::jwk_set{key.public_key()}.to_json();
            srv.route("GET /.well-known/openid-configuration", [iss](http::request, http::response_writer w) {
                w.set_header("Content-Type", "application/json");
                w.write(string::concat("{\"issuer\":\"", *iss, "\",\"jwks_uri\":\"", *iss, "/keys\",\"token_endpoint\":\"", *iss,
                                       "/token\",\"userinfo_endpoint\":\"", *iss, "/userinfo\",\"introspection_endpoint\":\"", *iss, "/introspect\"}"));
            });
            srv.route("GET /keys", [jwks](http::request, http::response_writer w) {
                w.set_header("Content-Type", "application/json");
                w.write(jwks);
            });
            tracked_ptr<std::atomic<int>> n = tokens;
            srv.route("POST /token", [n](http::request, http::response_writer w) {
                n->fetch_add(1);
                w.set_header("Content-Type", "application/json");
                w.write(R"({"access_token":"at-new","token_type":"Bearer","expires_in":3600})");
            });
            srv.route("GET /userinfo", [](http::request, http::response_writer w) {
                w.set_header("Content-Type", "application/json");
                w.write(R"({"sub":"ann"})");
            });
            tracked_ptr<std::atomic<int>> m = introspected;
            srv.route("POST /introspect", [m](http::request, http::response_writer w) {
                m->fetch_add(1);
                w.set_header("Content-Type", "application/json");
                w.write(R"({"active":true,"sub":"ann","client_id":"web"})");
            });
            ts.emplace(srv);
            *issuer = ts->url();
        }

        string id_token() const {
            auto c = encoding::json::object({{"iss", *issuer}, {"sub", "ann"}, {"aud", "web"}, {"exp", time::now().unix_seconds() + 3600}, {"iat", time::now().unix_seconds()}});
            return jose::jwt::sign(c, key);
        }
    };

    struct Asked {
        int status = 0;
        std::string challenge;
    };

    Asked ask(const http::server& s, const char* authorization) {
        auto req = http::test_request("GET", "/api");
        req.set_header("Authorization", string(authorization));
        http::response_recorder rec;
        rec.serve(s, req);
        return Asked{rec.status(), text(rec.header("WWW-Authenticate"))};
    }

    http::server protected_by(const net::oidc::bearer_auth& auth) {
        http::server s;
        s.use(auth);
        s.route("/", [](http::request, http::response_writer w) { w.write("in"); });
        return s;
    }
}

TEST(OAuth2Close_Tests, ATokenSourceAnswersClosedAfterClose) {
    Provider p;
    net::oauth2::config cfg;
    cfg.client_id = "web";
    cfg.client_secret = "a client secret";
    cfg.endpoints.token = string::concat(*p.issuer, "/token");
    net::oauth2::token held;
    held.access_token = "at-old";
    held.refresh_token = "rt-old";
    held.expiry = time::now() + std::chrono::hours(1);
    auto source = cfg.source(held);
    auto fresh = source.refresh();
    ASSERT_TRUE(fresh) << text(fresh.error().message());
    EXPECT_EQ(p.tokens->load(), 1);
    EXPECT_EQ(idle_of(cfg.http), 1u);   // the config's client is the program's: its pool
    const net::oauth2::token_source copy = source;
    copy.close();
    EXPECT_EQ(idle_of(cfg.http), 0u) << "the idle connection of the config's client left";
    // the secret and the tokens zeroed: NetCloseSecrets_Tests.TokenSourceCloseLetsTheSecretsGo counts their places
    auto later = source.token();
    ASSERT_FALSE(later);
    ASSERT_TRUE(later.error().transport());
    EXPECT_EQ(later.error().transport()->code(), io::errc::closed) << text(later.error().message());
    auto forced = source.refresh();
    ASSERT_FALSE(forced);
    EXPECT_EQ(p.tokens->load(), 1) << "a token asked for after close() was sent";
    // a client of the source sends nothing either: its Authorization answers closed
    auto through = source.client().get(string::concat(*p.issuer, "/userinfo"));
    ASSERT_FALSE(through);
    EXPECT_EQ(through.error().code(), io::errc::closed) << text(through.error().message());
    source.close();   // twice: nothing more
}

TEST(OAuth2Close_Tests, AProviderClosesTheClientItMade) {
    Provider p;
    auto made = net::oidc::provider::discover(*p.issuer);
    ASSERT_TRUE(made) << text(made.error().message());
    const string token = p.id_token();
    ASSERT_TRUE(made->verify(token, {.client_id = "web"}));
    const net::oidc::provider copy = *made;
    // a config made before the close shares the provider's client, its
    // pool (DESIGN 1347, O1): the connection the provider kept serves the
    // config's request, and the provider's close() ends the config's client
    net::oauth2::config cfg = made->config("web", "secret", "https://app.example/cb");
    auto& st = *net::oidc::detail::ProviderAccess::state(*made);
    EXPECT_EQ(http::detail::ClientAccess::pool(cfg.http).get(), http::detail::ClientAccess::pool(st.http).get()) << "a pool of the config's own";
    const size_t kept = idle_of(st.http);
    EXPECT_GE(kept, 1u);
    auto through = cfg.http.get(string::concat(*p.issuer, "/keys"));
    ASSERT_TRUE(through) << text(through.error().message());
    EXPECT_EQ(through->status(), 200);
    (void)through->text();
    EXPECT_EQ(idle_of(st.http), kept) << "the config's request took a connection of its own";
    copy.close();
    EXPECT_TRUE(http::detail::ClientAccess::pool(st.http)->closed.load()) << "the client the provider made is open";
    auto after = cfg.http.get(string::concat(*p.issuer, "/keys"));
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), io::errc::closed) << text(after.error().message());
    auto later = made->verify(token, {.client_id = "web"});
    ASSERT_FALSE(later);
    ASSERT_TRUE(later.error().transport());
    EXPECT_EQ(later.error().transport()->code(), io::errc::closed) << text(later.error().message());
    net::oauth2::token t;
    t.access_token = "at";
    auto info = made->userinfo(t, "ann");
    ASSERT_FALSE(info);
    ASSERT_TRUE(info.error().transport());
    EXPECT_EQ(info.error().transport()->code(), io::errc::closed);
    made->close();   // twice: nothing more
}

TEST(OAuth2Close_Tests, AProviderEndsItsUseOfAGivenClient) {
    Provider p;
    http::client given;
    auto prov = net::oidc::provider::discover(*p.issuer, given);
    ASSERT_TRUE(prov) << text(prov.error().message());
    ASSERT_TRUE(prov->verify(p.id_token(), {.client_id = "web"}));
    EXPECT_GE(idle_of(given), 1u);
    prov->close();
    EXPECT_EQ(idle_of(given), 0u);
    EXPECT_FALSE(http::detail::ClientAccess::pool(given)->closed.load()) << "the program's client closed";
    auto still = given.get(string::concat(*p.issuer, "/keys"));
    ASSERT_TRUE(still) << text(still.error().message());
    EXPECT_EQ(still->status(), 200);
}

TEST(OAuth2Close_Tests, BearerAuthRefusesEveryRequestAfterClose) {
    Provider p;
    net::oauth2::config c;
    c.client_id = "rs";
    c.client_secret = "the resource server's secret";
    c.endpoints.introspection = string::concat(*p.issuer, "/introspect");
    net::oidc::bearer_auth::options o;
    o.introspection_cache = std::chrono::minutes(1);
    net::oidc::bearer_auth auth(c, o);
    auto s = protected_by(auth);
    EXPECT_EQ(ask(s, "Bearer opaque").status, 200);
    EXPECT_EQ(ask(s, "Bearer opaque").status, 200);   // from the cache
    EXPECT_EQ(p.introspected->load(), 1);
    const net::oidc::bearer_auth copy = auth;
    copy.close();
    // the secret zeroed: NetCloseSecrets_Tests.BearerAuthCloseLetsTheIntrospectionSecretGo counts its places
    const Asked refused = ask(s, "Bearer opaque");
    EXPECT_EQ(refused.status, 401);
    EXPECT_NE(refused.challenge.find("invalid_token"), std::string::npos) << refused.challenge;
    EXPECT_EQ(p.introspected->load(), 1) << "a token introspected after close()";
    auth.close();   // twice: nothing more
}

TEST(OAuth2Close_Tests, BearerAuthOfAProviderRefusesAfterClose) {
    Provider p;
    auto prov = net::oidc::provider::discover(*p.issuer);
    ASSERT_TRUE(prov);
    net::oidc::bearer_auth::options o;
    o.audience = "web";
    o.require_jwt_type = false;
    net::oidc::bearer_auth auth(*prov, o);
    auto s = protected_by(auth);
    const std::string bearer = "Bearer " + text(p.id_token());
    EXPECT_EQ(ask(s, bearer.c_str()).status, 200);
    auth.close();
    EXPECT_EQ(ask(s, bearer.c_str()).status, 401);
    EXPECT_TRUE(prov->verify(p.id_token(), {.client_id = "web"})) << "the provider, the program's, closed with the middleware";
}

namespace {
    async::task<> held_keys(async::event release, tracked_ptr<std::atomic<int>> entered, string jwks, http::response_writer w) {
        entered->fetch_add(1);
        co_await release;
        w.set_header("Content-Type", "application/json");
        w.write(jwks);   // rules-lint: ok the writer's write takes the bytes into its buffer and never waits (response_writer's page); the response ends with the handler
    }

    // A provider whose key set is answered once `release` is set
    struct HeldKeys {
        jose::jwk key = jose::jwk::generate(jose::algorithm::es256, {.kid = "k1"});
        tracked_ptr<string> issuer = make_tracked<string>();
        tracked_ptr<std::atomic<int>> entered = make_tracked<std::atomic<int>>(0);
        async::event release;
        optional<http::test_server> ts;

        HeldKeys() {
            http::server srv;
            tracked_ptr<string> iss = issuer;
            string jwks = jose::jwk_set{key.public_key()}.to_json();
            srv.route("GET /.well-known/openid-configuration", [iss](http::request, http::response_writer w) {
                w.set_header("Content-Type", "application/json");
                w.write(string::concat("{\"issuer\":\"", *iss, "\",\"jwks_uri\":\"", *iss, "/keys\"}"));
            });
            async::event rel = release;
            tracked_ptr<std::atomic<int>> in = entered;
            srv.route("GET /keys", [rel, in, jwks](http::request, http::response_writer w) {
                return held_keys(rel, in, jwks, w);
            });
            ts.emplace(srv);
            *issuer = ts->url();
        }

        ~HeldKeys() {
            release.set();
        }

        string id_token() const {
            auto c = encoding::json::object({{"iss", *issuer}, {"sub", "ann"}, {"aud", "web"}, {"exp", time::now().unix_seconds() + 3600}, {"iat", time::now().unix_seconds()}});
            return jose::jwt::sign(c, key);
        }
    };
}

// The key fetch in flight through the program's client while the provider
// closes ends with its request after the close: the set it brings is not
// kept, and a bearer_auth over the provider refuses the token (the page:
// "no key set is fetched after it"). The review's probe (round 0); on the
// old code the set stayed and the middleware answered 200
TEST(OAuth2Close_Tests, BearerAuthOverAProviderClosedDuringItsKeyFetch) {
    HeldKeys p;
    http::client given;
    auto prov = net::oidc::provider::discover(*p.issuer, given);
    ASSERT_TRUE(prov) << text(prov.error().message());
    net::oidc::bearer_auth::options o;
    o.audience = "web";
    o.require_jwt_type = false;
    net::oidc::bearer_auth auth(*prov, o);
    auto s = protected_by(auth);
    const string token = p.id_token();
    auto verifying = async::spawn(prov->async_verify(token, {.client_id = "web"}));
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);   // a net, the wait is on the condition
    while (p.entered->load() == 0 && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_EQ(p.entered->load(), 1) << "the key fetch never reached the server";
    prov->close();
    p.release.set();
    auto v = verifying.wait();
    EXPECT_FALSE(v) << "the verify that started before close() was answered with the set the close dropped";
    if (!v) {
        ASSERT_TRUE(v.error().transport());
        EXPECT_EQ(v.error().transport()->code(), io::errc::closed) << text(v.error().message());
    }
    auto& st = *net::oidc::detail::ProviderAccess::state(*prov);
    EXPECT_FALSE(st.keys.load()) << "the key set the fetch brought after close() kept";
    const std::string bearer = "Bearer " + text(token);
    const Asked refused = ask(s, bearer.c_str());
    EXPECT_EQ(refused.status, 401) << "a bearer_auth over the closed provider let a token in";
    EXPECT_NE(refused.challenge.find("the provider is closed"), std::string::npos) << refused.challenge;
    auto after = prov->verify(token, {.client_id = "web"});
    ASSERT_FALSE(after);
}

// A bearer_auth over a closed provider looks at the close, not at the key
// word: a set stored there after the close (as a fetch of the old code did)
// lets no token in. On the old code the middleware verified with that set
TEST(OAuth2Close_Tests, BearerAuthOverAClosedProviderRefusesWhateverItsKeysHold) {
    Provider p;
    http::client given;
    auto prov = net::oidc::provider::discover(*p.issuer, given);
    ASSERT_TRUE(prov) << text(prov.error().message());
    net::oidc::bearer_auth::options o;
    o.audience = "web";
    o.require_jwt_type = false;
    net::oidc::bearer_auth auth(*prov, o);
    auto s = protected_by(auth);
    const std::string bearer = "Bearer " + text(p.id_token());
    EXPECT_EQ(ask(s, bearer.c_str()).status, 200);
    prov->close();
    auto& st = *net::oidc::detail::ProviderAccess::state(*prov);
    tracked_ptr<net::oidc::detail::KeySet> late = make_tracked<net::oidc::detail::KeySet>();
    late->set = jose::jwk_set{p.key.public_key()};
    st.keys.store(late);   // the key word holds a set after the close
    const Asked refused = ask(s, bearer.c_str());
    EXPECT_EQ(refused.status, 401) << "a bearer_auth over the closed provider let a token in";
    EXPECT_NE(refused.challenge.find("invalid_token"), std::string::npos) << refused.challenge;
}
