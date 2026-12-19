//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The authentications (auth.h, detail/auth.h, the client's 401): MD5 by
// RFC 1321's test suite; Digest's response by RFC 2617's and RFC 7616's
// examples (MD5, SHA-256, SHA-512/256 with userhash and username*); the
// challenges and credentials read; Basic both ways (Go's r.BasicAuth and
// SetBasicAuth); the server's digest_auth against curl --digest and
// Python's urllib (HTTPDigestAuthHandler); the client's Digest and Basic
// against a Digest server of Python's standard library (py_digest), every
// algorithm, auth-int, userhash, stale; the client's protection spaces
// remembered, a wrong password, a redirect to another host, a URL's
// user:password@.
#include <sgcl/crypto/md5.h>
#include <tests/types.h>
#include <tests/common/memory_meter_internal.h>
#include <tests/net/helper_process.h>
#include <tests/net/http/loopback_dial.h>
#include <tests/source_root.h>
#include <sgcl/net/http/http.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/auth_state.h>
#include <src/net/http/request_state.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;
    using http::detail::DigestAlgorithm;
    using http::detail::DigestHash;
    using http::detail::DigestInput;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    std::string shell(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    struct Running {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        std::string base;

        explicit Running(http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            base = "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port());
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        sgcl::string url(const std::string& path) const {
            return sgcl::string(base + path);
        }
    };

    // The Python Digest server: its base URL, "" when there is no python3.
    // It ends on every outcome of the test (helper_process.h): stopped by
    // its pid when the test ends, whether or not it can still be reached (a
    // /quit that did not get through left pclose waiting for it forever:
    // fix-load-net, 2026-10-16), and on its own when this program is killed
    // first (server.py watches its parent)
    struct PyDigest {
        std::optional<test_helpers::helper_process> p;
        std::string base;

        PyDigest() {
            if (!test_helpers::have_tool("python3")) {
                return;
            }
            p.emplace("python3 '" + (source_root() / "tests/net/http/py_digest/server.py").string() + "'", test_helpers::ServeCap);
            if (const int port = *p ? p->read_port() : 0) {
                base = "http://127.0.0.1:" + std::to_string(port);
            }
        }
    };

    optional<crypto::secret_text> ann_password(const sgcl::string& user) {
        if (user == "ann" || user == "Jäsøn Doe") {
            return crypto::secret_text("secret");
        }
        return nullopt;
    }
}

// --- Digest's computations (MD5's own vectors are tests/crypto/md5.cpp's) -----------------------------------------------------------

TEST(HttpAuthDigest_Tests, TheRfcExamples) {
    // RFC 2617 §3.5 (MD5, qop auth)
    DigestInput a;
    a.algorithm = DigestAlgorithm{DigestHash::md5, false};
    a.user = "Mufasa";
    a.realm = "testrealm@host.com";
    a.password = "Circle Of Life";
    a.method = "GET";
    a.uri = "/dir/index.html";
    a.nonce = "dcd98b7102dd2f0e8b11d0f600bfb0c093";
    a.cnonce = "0a4f113b";
    a.nc = "00000001";
    a.qop = "auth";
    EXPECT_EQ(http::detail::digest_response(a), "6629fae49393a05397450978507c4ef1");
    // RFC 7616 §3.9.1, MD5 and SHA-256
    DigestInput b;
    b.algorithm = DigestAlgorithm{DigestHash::md5, false};
    b.user = "Mufasa";
    b.realm = "http-auth@example.org";
    b.password = "Circle of Life";
    b.method = "GET";
    b.uri = "/dir/index.html";
    b.nonce = "7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v";
    b.cnonce = "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ";
    b.nc = "00000001";
    b.qop = "auth";
    EXPECT_EQ(http::detail::digest_response(b), "8ca523f5e9506fed4657c9700eebdbec");
    b.algorithm = DigestAlgorithm{DigestHash::sha256, false};
    EXPECT_EQ(http::detail::digest_response(b), "753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf8db5856cb6c1");
    // RFC 7616 §3.9.2, SHA-512-256 and userhash: the inputs of the RFC's
    // example; its printed userhash and response are not the hashes of
    // them (Python's hashlib gives these, as this does)
    DigestInput c;
    c.algorithm = DigestAlgorithm{DigestHash::sha512_256, false};
    c.user = "J\xc3\xa4s\xc3\xb8n Doe";
    c.realm = "api@example.org";
    c.password = "Secret, or not?";
    c.method = "GET";
    c.uri = "/doe.json";
    c.nonce = "5TsQWLVdgBdmrQ0XsxbDODV+57QdFR34I9HAbC/RVvkK";
    c.cnonce = "NTg6RKcb9boFIAS3KrFK9BGeh+iDa/sm6jUMp2wds69v";
    c.nc = "00000001";
    c.qop = "auth";
    EXPECT_EQ(http::detail::digest_response(c), "3798d4131c277846293534c3edc11bd8a5e4cdcbff78b05db9d95eeb1cec68a5");
    EXPECT_EQ(http::detail::digest_hex(DigestHash::sha512_256, "J\xc3\xa4s\xc3\xb8n Doe:api@example.org"),
              "793263caabb707a56211940d90411ea4a575adeccb7e360aeb624ed06ece9b0b");
    EXPECT_EQ(http::detail::encode_ext_value("J\xc3\xa4s\xc3\xb8n Doe"), "UTF-8''J%C3%A4s%C3%B8n%20Doe");
    EXPECT_EQ(*http::detail::decode_ext_value("UTF-8''J%C3%A4s%C3%B8n%20Doe"), "J\xc3\xa4s\xc3\xb8n Doe");
    EXPECT_FALSE(http::detail::decode_ext_value("ISO-8859-1''abc"));
    EXPECT_FALSE(http::detail::decode_ext_value("UTF-8''%G1"));
    // the algorithms' names both ways
    for (const char* name : {"MD5", "MD5-sess", "SHA-256", "SHA-256-sess", "SHA-512-256", "SHA-512-256-sess"}) {
        auto x = http::detail::digest_algorithm(name);
        ASSERT_TRUE(x) << name;
        EXPECT_EQ(http::detail::digest_algorithm_name(*x), name);
    }
    EXPECT_TRUE(http::detail::digest_algorithm("sha-256"));
    EXPECT_FALSE(http::detail::digest_algorithm("SHA-1"));
    EXPECT_FALSE(http::detail::digest_algorithm("-sess"));
}

TEST(HttpAuthDigest_Tests, ChallengesRead) {
    using http::detail::parse_challenges;
    auto one = parse_challenges(R"(Digest realm="a, b", qop="auth, auth-int", nonce="x\"y", algorithm=SHA-256, stale=true)");
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].scheme, "Digest");
    EXPECT_EQ(*one[0].param("realm"), "a, b");
    EXPECT_EQ(*one[0].param("qop"), "auth, auth-int");
    EXPECT_EQ(*one[0].param("nonce"), "x\"y");
    EXPECT_EQ(*one[0].param("ALGORITHM"), "SHA-256");
    EXPECT_EQ(*one[0].param("stale"), "true");
    auto many = parse_challenges(R"(Newauth realm="apps", type=1, title="Login to \"apps\"", Basic realm="simple", Bearer abc.def==, Negotiate)");
    ASSERT_EQ(many.size(), 4u);
    EXPECT_EQ(many[0].scheme, "Newauth");
    EXPECT_EQ(*many[0].param("title"), "Login to \"apps\"");
    EXPECT_EQ(many[1].scheme, "Basic");
    EXPECT_EQ(*many[1].param("realm"), "simple");
    EXPECT_EQ(many[2].scheme, "Bearer");
    EXPECT_EQ(many[2].token68, "abc.def==");
    EXPECT_EQ(many[3].scheme, "Negotiate");
    EXPECT_TRUE(many[3].params.empty());
    // what does not read ends the list there: an unterminated string, a
    // control escaped or not (RFC 9110 §5.6.4: quoted-pair is HTAB, SP,
    // VCHAR or obs-text), DEL
    EXPECT_EQ(parse_challenges(R"(Digest realm="unterminated)").size(), 1u);
    for (std::string bad : {std::string("Digest realm=\"a\\\x01b\", nonce=\"n\""), std::string("Digest realm=\"a\x01b\", nonce=\"n\""),
                            std::string("Digest realm=\"a\x7f\", nonce=\"n\"")}) {
        auto got = parse_challenges(bad);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_FALSE(got[0].param("realm"));
        EXPECT_FALSE(got[0].param("nonce"));
    }
    auto obs = parse_challenges("Digest realm=\"caf\xc3\xa9 \\\"x\\\"\"");
    ASSERT_EQ(obs.size(), 1u);
    EXPECT_EQ(*obs[0].param("realm"), "caf\xc3\xa9 \"x\"");   // obs-text and quoted-pairs kept
    EXPECT_TRUE(parse_challenges("").empty());
    EXPECT_TRUE(parse_challenges(", ,").empty());
    EXPECT_EQ(parse_challenges("Basic").size(), 1u);
    // Basic's credentials
    auto creds = http::detail::read_basic("Basic " + text(encoding::base64::standard.encode("ann:pa:ss")));
    ASSERT_TRUE(creds);
    EXPECT_EQ(creds->user, "ann");
    EXPECT_TRUE(creds->password.equals("pa:ss"));   // the first colon parts them; the password in a secret_text
    EXPECT_TRUE(http::detail::read_basic("basic " + text(encoding::base64::standard.encode("a:b"))));   // a scheme without case
    EXPECT_FALSE(http::detail::read_basic("Basic !!!"));
    EXPECT_FALSE(http::detail::read_basic("Basic " + text(encoding::base64::standard.encode("nocolon"))));
    EXPECT_FALSE(http::detail::read_basic("Bearer x"));
    EXPECT_TRUE(http::detail::basic_credentials("Aladdin", "open sesame").equals("Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ=="));   // RFC 7617 §2; a secret_text (DESIGN 1033)
}

// --- Basic ----------------------------------------------------------------------------------

TEST(HttpAuthBasic_Tests, BothSides) {
    tracked_ptr calls = make_tracked<std::atomic<int>>(0);
    http::server s;
    s.use(http::basic_auth("admin area", [calls](const sgcl::string& u, string_view p) {
        ++*calls;
        return u == "ann" && p == "pa:ss";
    }));
    s.route("GET /me", [](http::request r, http::response_writer w) { w.write(r.authenticated_user()); });
    Running run(s);
    http::client c;
    auto none = c.get(run.url("/me"));
    ASSERT_TRUE(none) << text(none.error().message());
    EXPECT_EQ(none->status(), 401);
    EXPECT_EQ(none->header("WWW-Authenticate"), "Basic realm=\"admin area\", charset=\"UTF-8\"");
    (void)none->text();
    http::request good("GET", run.url("/me"));
    good.set_basic_auth("ann", "pa:ss");
    // the request's Authorization secret, never a field (DESIGN 1033): the header shows nothing
    EXPECT_EQ(good.header("Authorization"), "");
    EXPECT_TRUE(good.authorization().equals(std::string("Basic ") + std::string(encoding::base64::standard.encode("ann:pa:ss").as_string_view())));
    auto basic = good.basic_auth();
    ASSERT_TRUE(basic);
    EXPECT_EQ(basic->user, "ann");
    EXPECT_TRUE(basic->password.equals("pa:ss"));
    auto ok = c.send(good);
    ASSERT_TRUE(ok) << text(ok.error().message());
    EXPECT_EQ(*ok->text(), "ann");
    http::request bad("GET", run.url("/me"));
    bad.set_basic_auth("ann", "nope");
    auto refused = c.send(bad);
    ASSERT_TRUE(refused) << text(refused.error().message());
    EXPECT_EQ(refused->status(), 401);
    (void)refused->text();
    EXPECT_EQ(calls->load(), 2);
    // curl as the client
    if (test_helpers::have_tool("curl")) {
        EXPECT_EQ(shell("curl -s -m 60 -u 'ann:pa:ss' " + text(run.url("/me"))), "ann");
        EXPECT_EQ(shell("curl -s -m 60 -o /dev/null -w '%{http_code}' -u ann:x " + text(run.url("/me"))), "401");
    }
    // without a middleware, no user; a request of no Authorization has no basic_auth
    EXPECT_EQ(http::test_request("GET", "/").authenticated_user(), "");
    EXPECT_FALSE(http::test_request("GET", "/").basic_auth());
}

// DESIGN 769: the hook of basic_auth reads the password as a view of the
// bytes the client sent, equal to them whatever they hold (a colon, bytes
// past ASCII, nothing at all); the Digest lookup answers a secret_text; the
// request keeps its own copy of what set_basic_auth and set_credentials
// were given; a moved-from secret is an empty one; credentials copy
TEST(HttpAuthBasic_Tests, TheHookSeesThePasswordTheClientSent) {
    // set_basic_auth reads both where they lie (DESIGN 973): the user goes into the field's value, not kept
    static_assert(std::is_same_v<decltype(&http::request::set_basic_auth), http::request& (http::request::*)(string_view, string_view) noexcept>);
    // set_credentials in both forms (RULES 3.17): the view, which a literal, a const char* and a string
    // take, and a secret_text as itself (a template that only a secret_text deduces, so that a literal
    // is not ambiguous between the two)
    using SetCredentials = http::request& (http::request::*)(const sgcl::string&, string_view) noexcept;
    static_assert(std::is_same_v<decltype(static_cast<SetCredentials>(&http::request::set_credentials)), SetCredentials>);
    static_assert(requires(http::request& r, const char* p, const sgcl::string& s, const crypto::secret_text& t) {
        { r.set_credentials("ann", "secret") } -> std::same_as<http::request&>;
        { r.set_credentials("ann", p) } -> std::same_as<http::request&>;
        { r.set_credentials("ann", s) } -> std::same_as<http::request&>;
        { r.set_credentials("ann", t) } -> std::same_as<http::request&>;
        { r.set_credentials("ann", crypto::secret_text("x")) } -> std::same_as<http::request&>;
    });
    static_assert(noexcept(std::declval<http::request&>().set_credentials(std::declval<const sgcl::string&>(), std::declval<const crypto::secret_text&>())));
    static_assert(std::is_same_v<decltype(http::credentials::password), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(ann_password(sgcl::string())), optional<crypto::secret_text>>);
    static_assert(std::is_constructible_v<http::basic_auth, const sgcl::string&, bool (*)(const sgcl::string&, string_view)>);
    static_assert(std::is_constructible_v<http::digest_auth, const sgcl::string&, optional<crypto::secret_text> (*)(const sgcl::string&)>);
    const char* const passwords[] = {"pa:ss", "", "caf\xc3\xa9 \xe2\x82\xac:\x01", "x"};
    tracked_ptr seen = make_tracked<std::vector<std::string>>();
    tracked_ptr lock = make_tracked<std::mutex>();
    http::server s;
    s.use(http::basic_auth("b", [seen, lock](const sgcl::string& u, string_view p) {
        std::lock_guard<std::mutex> g(*lock);
        seen->push_back(std::string(u.as_string_view()) + "|" + std::string(p));
        return u == "ann";
    }));
    s.route("GET /me", [](http::request r, http::response_writer w) { w.write(r.authenticated_user()); });
    Running run(s);
    http::client c;
    for (const char* pw : passwords) {
        http::request req("GET", run.url("/me"));
        req.set_basic_auth("ann", pw);
        auto back = req.basic_auth();
        ASSERT_TRUE(back);
        EXPECT_EQ(back->user, "ann");
        EXPECT_TRUE(back->password.equals(pw));
        auto r = c.send(req);
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(*r->text(), "ann");
    }
    {
        std::lock_guard<std::mutex> g(*lock);
        ASSERT_EQ(seen->size(), 4u);
        for (size_t i = 0; i < 4; ++i) {
            EXPECT_EQ((*seen)[i], "ann|" + std::string(passwords[i]));
        }
    }
    // the request's copy is its own: the string it was read from changes
    sgcl::string pw("first");
    http::request own("GET", run.url("/me"));
    own.set_basic_auth("ann", pw.as_string_view());
    http::request later("GET", run.url("/me"));
    later.set_credentials("ann", pw.as_string_view());
    pw = "changed";
    EXPECT_TRUE(own.basic_auth()->password.equals("first"));
    auto& impl = http::detail::RequestAccess::impl(later);
    ASSERT_TRUE(impl->credentials);
    EXPECT_TRUE(impl->credentials->password.equals("first"));
    EXPECT_EQ(impl->credentials->user, "ann");
    // a secret_text as itself: copied into the request's own secret_text, its storage apart
    crypto::secret_text held("a secret of the program, longer than 64 bytes, so that it lies in a block of its own");
    http::request from_secret("GET", run.url("/me"));
    from_secret.set_credentials("ann", held);
    auto& secret_impl = http::detail::RequestAccess::impl(from_secret);
    ASSERT_TRUE(secret_impl->credentials);
    EXPECT_TRUE(secret_impl->credentials->password == held);
    EXPECT_NE(secret_impl->credentials->password.as_span().data(), held.as_span().data());
    held.clear();
    EXPECT_TRUE(secret_impl->credentials->password.equals("a secret of the program, longer than 64 bytes, so that it lies in a block of its own"));
    auto sent = c.send(from_secret);   // the 401 of basic_auth answered with the request's copy
    ASSERT_TRUE(sent) << text(sent.error().message());
    EXPECT_EQ(*sent->text(), "ann");
    {
        std::lock_guard<std::mutex> g(*lock);
        ASSERT_EQ(seen->size(), 5u);
        EXPECT_EQ(seen->back(), "ann|a secret of the program, longer than 64 bytes, so that it lies in a block of its own");
    }
    // a moved-from secret given: an empty password (the move zeroed it)
    crypto::secret_text moved("gone");
    crypto::secret_text taken = std::move(moved);
    EXPECT_TRUE(moved.empty());
    http::credentials cred{"ann", std::move(moved)};
    EXPECT_TRUE(cred.password.empty());
    EXPECT_TRUE(taken.equals("gone"));
    cred.password = "kept";
    const http::credentials copy = cred;   // the struct copies its secret with itself
    EXPECT_TRUE(copy.password == cred.password);
    EXPECT_NE(copy.password.as_span().data(), cred.password.as_span().data());
    // the Digest lookup's secret_text, read for HA1: a literal answers
    http::server d;
    d.use(http::digest_auth("d", [](const sgcl::string& u) -> optional<crypto::secret_text> {
        if (u == "ann") {
            return crypto::secret_text("pa:ss");
        }
        return nullopt;
    }));
    d.route("GET /me", [](http::request r, http::response_writer w) { w.write(r.authenticated_user()); });
    Running dr(d);
    http::client dc;
    dc.credentials = http::credentials{"ann", "pa:ss"};
    auto got = dc.get(dr.url("/me"));
    ASSERT_TRUE(got) << text(got.error().message());
    EXPECT_EQ(*got->text(), "ann");
    http::client wrong;
    wrong.credentials = http::credentials{"ann", "pa:sS"};
    auto refused = wrong.get(dr.url("/me"));
    ASSERT_TRUE(refused) << text(refused.error().message());
    EXPECT_EQ(refused->status(), 401);
    (void)refused->text();
}

// --- Digest, the server ---------------------------------------------------------------------

TEST(HttpAuthDigestServer_Tests, AgainstCurlAndPython) {
    for (int k : {0, 1, 2}) {
        http::digest_auth::options o;
        o.algorithms = k == 0 ? vector<http::digest_auth::algorithm>{http::digest_auth::algorithm::sha256, http::digest_auth::algorithm::md5}
                       : k == 1 ? vector<http::digest_auth::algorithm>{http::digest_auth::algorithm::md5}
                                : vector<http::digest_auth::algorithm>{http::digest_auth::algorithm::sha512_256};
        http::server s;
        s.use(http::digest_auth("files", ann_password, o));
        s.route("/me", [](http::request r, http::response_writer w) { w.write(r.authenticated_user()); });
        Running run(s);
        http::client c;
        auto none = c.get(run.url("/me"));
        ASSERT_TRUE(none) << text(none.error().message());
        EXPECT_EQ(none->status(), 401);
        auto challenges = none->headers().get_all("WWW-Authenticate");
        EXPECT_EQ(challenges.size(), o.algorithms.size());
        EXPECT_NE(text(challenges[0]).find("qop=\"auth\""), std::string::npos);
        (void)none->text();
        if (test_helpers::have_tool("curl")) {
            EXPECT_EQ(shell("curl -s -m 60 --digest -u ann:secret " + text(run.url("/me?x=1"))), "ann") << k;
            EXPECT_EQ(shell("curl -s -m 60 -o /dev/null -w '%{http_code}' --digest -u ann:wrong " + text(run.url("/me"))), "401") << k;
        }
        if (k != 2) {   // Python's urllib: MD5 and SHA-256
            const std::string py = "python3 -c \"import urllib.request as u; m=u.HTTPPasswordMgrWithDefaultRealm(); m.add_password(None,'" + run.base +
                                   "','ann','secret'); o=u.build_opener(u.HTTPDigestAuthHandler(m)); print(o.open('" + run.base +
                                   "/me', timeout=60).read().decode(), end='')\" 2>&1";
            EXPECT_EQ(shell(py), "ann") << k;
        }
    }
}

TEST(HttpAuthDigestServer_Tests, ReplaysStaleAndAuthInt) {
    async::manual_clock clock;
    clock.install();
    http::server s;
    s.use(http::digest_auth("r", ann_password, {.algorithms = {http::digest_auth::algorithm::sha256}, .auth_int = true}));
    s.route("/me", [](http::request r, http::response_writer w) -> async::task<> {
        auto body = co_await r.async_text();
        w.write(r.authenticated_user() + ":" + *body);
    });
    auto ask = [&](const char* method, const sgcl::string& authorization, const char* body) {
        auto req = http::test_request(method, "/me", sgcl::string(body));
        if (!authorization.empty()) {
            req.set_header("Authorization", authorization);
        }
        http::response_recorder rec;
        rec.serve(s, req);
        return std::make_pair(rec.status(), rec);
    };
    auto first = ask("GET", "", "");
    ASSERT_EQ(first.first, 401);
    auto ch = http::detail::parse_challenges(first.second.header("WWW-Authenticate").as_string_view());
    ASSERT_EQ(ch.size(), 1u);
    const std::string nonce = *ch[0].param("nonce");
    const std::string opaque = *ch[0].param("opaque");
    auto authorization = [&](const char* method, const char* qop, const char* nc, std::string_view body) {
        DigestInput in;
        in.algorithm = DigestAlgorithm{DigestHash::sha256, false};
        in.user = "ann";
        in.realm = "r";
        in.password = "secret";
        in.method = method;
        in.uri = "/me";
        in.nonce = nonce;
        in.cnonce = "c0";
        in.nc = nc;
        in.qop = qop;
        const std::string bh = http::detail::digest_hex(DigestHash::sha256, body);
        in.body_hash = bh;
        return sgcl::string("Digest username=\"ann\", realm=\"r\", nonce=\"" + nonce + "\", uri=\"/me\", algorithm=SHA-256, qop=" + qop +
                            ", nc=" + nc + ", cnonce=\"c0\", opaque=\"" + opaque + "\", response=\"" + http::detail::digest_response(in) + "\"");
    };
    auto ok = ask("GET", authorization("GET", "auth", "00000001", ""), "");
    EXPECT_EQ(ok.first, 200);
    EXPECT_EQ(text(ok.second.body()), "ann:");
    EXPECT_EQ(ask("GET", authorization("GET", "auth", "00000001", ""), "").first, 401);   // the same count again: a replay
    EXPECT_EQ(ask("GET", authorization("GET", "auth", "00000002", ""), "").first, 200);
    // auth-int: the body in the hash, and the handler reads it after
    auto integ = ask("POST", authorization("POST", "auth-int", "00000003", "the body"), "the body");
    EXPECT_EQ(integ.first, 200);
    EXPECT_EQ(text(integ.second.body()), "ann:the body");
    EXPECT_EQ(ask("POST", authorization("POST", "auth-int", "00000004", "the body"), "another").first, 401);   // the body changed
    // a name not known, its response made with no password: refused (an
    // unknown name is hashed as a known one, for the time, never let in)
    {
        DigestInput in;
        in.algorithm = DigestAlgorithm{DigestHash::sha256, false};
        in.user = "nobody";
        in.realm = "r";
        in.password = "";
        in.method = "GET";
        in.uri = "/me";
        in.nonce = nonce;
        in.cnonce = "c0";
        in.nc = "00000009";
        in.qop = "auth";
        const std::string bh = http::detail::digest_hex(DigestHash::sha256, "");
        in.body_hash = bh;
        const sgcl::string nobody("Digest username=\"nobody\", realm=\"r\", nonce=\"" + nonce +
                                  "\", uri=\"/me\", algorithm=SHA-256, qop=auth, nc=00000009, cnonce=\"c0\", opaque=\"" + opaque +
                                  "\", response=\"" + http::detail::digest_response(in) + "\"");
        EXPECT_EQ(ask("GET", nobody, "").first, 401);
    }
    // another uri, another realm, a nonce not ours: refused
    std::string forged = text(authorization("GET", "auth", "00000005", ""));
    auto replace = [](std::string s, const std::string& a, const std::string& b) {
        s.replace(s.find(a), a.size(), b);
        return s;
    };
    EXPECT_EQ(ask("GET", sgcl::string(replace(forged, "uri=\"/me\"", "uri=\"/other\"")), "").first, 401);
    EXPECT_EQ(ask("GET", sgcl::string(replace(forged, "nonce=\"" + nonce, "nonce=\"AAAA" + nonce.substr(4))), "").first, 401);
    // the right password on an old nonce: stale=true, a new nonce offered
    clock.advance(std::chrono::minutes(6));
    auto stale = ask("GET", authorization("GET", "auth", "00000006", ""), "");
    EXPECT_EQ(stale.first, 401);
    EXPECT_NE(text(stale.second.header("WWW-Authenticate")).find("stale=true"), std::string::npos);
    // auth-int on the old nonce: its MAC is the server's, so the body is read
    // and hashed first; the right response is then told stale, a wrong one
    // (another body) is not
    auto stale_int = ask("POST", authorization("POST", "auth-int", "00000007", "the body"), "the body");
    EXPECT_EQ(stale_int.first, 401);
    EXPECT_NE(text(stale_int.second.header("WWW-Authenticate")).find("stale=true"), std::string::npos);
    auto wrong_int = ask("POST", authorization("POST", "auth-int", "00000008", "the body"), "another");
    EXPECT_EQ(wrong_int.first, 401);
    EXPECT_EQ(text(wrong_int.second.header("WWW-Authenticate")).find("stale=true"), std::string::npos);
    clock.uninstall();
    EXPECT_THROW(http::digest_auth("r", ann_password, {.algorithms = {}}), std::invalid_argument);
}

// The counts of the nonces under the keyed hash (the audit's group g): a
// client asks for challenges until it holds nonces whose std::hash share a
// bucket, then sends them. What the counts answer: a count above the last
// taken, a replay refused, each nonce its own, the counts of nonces past
// their lifetime dropped at the sweep
TEST(HttpAuthDigestServer_Tests, NonceCountsAreKeyed) {
    using State = http::detail::DigestAuthState;
    static_assert(std::is_same_v<decltype(State::counts)::hasher, sgcl::detail::KeyedHash>);
    State st;
    st.realm = "r";
    const int64_t t0 = 1'000'000;
    std::vector<std::string> nonces;
    for (int i = 0; i < 1000; ++i) {
        nonces.push_back(text(st.make_nonce(t0)));
    }
    for (auto& n : nonces) {
        EXPECT_TRUE(st.take_count(n, 1, t0));
    }
    EXPECT_EQ(st.counts.size(), nonces.size());   // 8 random bytes each: no two alike
    for (auto& n : nonces) {
        EXPECT_FALSE(st.take_count(n, 1, t0));   // replayed
    }
    EXPECT_TRUE(st.take_count(nonces[0], 3, t0));
    EXPECT_FALSE(st.take_count(nonces[0], 2, t0));   // below the last
    EXPECT_TRUE(st.take_count(nonces[1], 2, t0));    // another nonce's count
    // past the lifetime: the sweep drops them all, the one taken now is new
    const int64_t later = t0 + st.lifetime_ms + 1;
    EXPECT_TRUE(st.take_count(nonces[0], 1, later));
    EXPECT_EQ(st.counts.size(), 1u);
}

// --- HA1 never in a freed block -----------------------------------------------------------------

namespace {
    // The runs of 32 or more lower-case hex digits in the blocks the program's
    // operator delete frees while armed, on every thread, each kept with its
    // block's number (up to 256 digits a run; the probe runs inside operator
    // delete: static storage, nothing allocated, no lock). HA1 is 32 (MD5) or
    // 64 hex digits, password-equivalent for its realm (RFC 7616 §5.2): a
    // block that held it went back to malloc with it unzeroed (RULES 3.17)
    struct FreedHex {
        static constexpr size_t Slots = 4096;
        static constexpr size_t Width = 256;
        std::atomic<bool> armed{false};
        std::atomic<size_t> inside{0};
        std::atomic<size_t> used{0};
        std::atomic<size_t> lost{0};
        std::atomic<size_t> blocks{0};
        size_t block[Slots];
        size_t length[Slots];
        char digits[Slots][Width];
    };

    FreedHex freed_hex;

    bool lower_hex(unsigned char c) noexcept {
        return uint8_t(c - '0') <= 9 || uint8_t(c - 'a') <= 5;
    }

    void record_hex(const void* p, size_t n) noexcept {
        FreedHex& f = freed_hex;
        f.inside.fetch_add(1, std::memory_order_seq_cst);
        if (f.armed.load(std::memory_order_seq_cst)) {
            const auto* b = static_cast<const unsigned char*>(p);
            size_t id = 0;
            for (size_t i = 0; i < n;) {
                if (!lower_hex(b[i])) {
                    ++i;
                    continue;
                }
                size_t j = i;
                while (j < n && lower_hex(b[j])) {
                    ++j;
                }
                if (j - i >= 32) {
                    if (id == 0) {
                        id = f.blocks.fetch_add(1, std::memory_order_relaxed) + 1;
                    }
                    const size_t slot = f.used.fetch_add(1, std::memory_order_relaxed);
                    if (slot < FreedHex::Slots) {
                        const size_t len = std::min(j - i, FreedHex::Width);
                        for (size_t k = 0; k < len; ++k) {
                            f.digits[slot][k] = char(b[i + k]);
                        }
                        f.length[slot] = len;
                        f.block[slot] = id;
                    } else {
                        f.lost.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                i = j;
            }
        }
        f.inside.fetch_sub(1, std::memory_order_seq_cst);
    }

    // Armed from its construction to stop(); the probe installed for the
    // test's time. A store of armed and a load of inside on one side, the
    // other way round on the probe's (seq_cst both): after stop() no probe
    // writes a slot (RULES 14, pitfall 23)
    struct FreedHexWatch {
        FreedHexWatch() {
            FreedHex& f = freed_hex;
            f.used.store(0);
            f.lost.store(0);
            f.blocks.store(0);
            memory_meter_detail::free_probe().store(record_hex, std::memory_order_release);
            f.armed.store(true, std::memory_order_seq_cst);
        }

        FreedHexWatch(const FreedHexWatch&) = delete;
        FreedHexWatch& operator=(const FreedHexWatch&) = delete;

        ~FreedHexWatch() {
            stop();
            memory_meter_detail::free_probe().store(nullptr, std::memory_order_release);
        }

        void stop() noexcept {
            freed_hex.armed.store(false, std::memory_order_seq_cst);
            while (freed_hex.inside.load(std::memory_order_seq_cst) != 0) {
                std::this_thread::yield();
            }
        }

        // The blocks freed with the digits in a run (stop() first)
        static size_t blocks_with(std::string_view digits) noexcept {
            const FreedHex& f = freed_hex;
            const size_t n = std::min(f.used.load(), FreedHex::Slots);
            size_t found = 0;
            size_t last = 0;
            for (size_t s = 0; s < n; ++s) {
                if (f.block[s] != last && std::string_view(f.digits[s], f.length[s]).find(digits) != std::string_view::npos) {
                    ++found;
                    last = f.block[s];
                }
            }
            return found;
        }

        static size_t lost() noexcept {
            return freed_hex.lost.load();
        }
    };

    // H(text) in hex, on the stack: a needle the test makes is never a block of its own that a later
    // block of the window could reuse with its bytes
    struct HexOnStack {
        char digits[64];
        size_t size;

        std::string_view view() const noexcept {
            return std::string_view(digits, size);
        }
    };

    HexOnStack md5_hex_on_stack(std::string_view a, std::string_view b, std::string_view c) {
        crypto::md5 h;
        h.update(span<const byte>(reinterpret_cast<const byte*>(a.data()), a.size()));
        h.update(span<const byte>(reinterpret_cast<const byte*>(":"), 1));
        h.update(span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()));
        h.update(span<const byte>(reinterpret_cast<const byte*>(":"), 1));
        h.update(span<const byte>(reinterpret_cast<const byte*>(c.data()), c.size()));
        const auto d = h.digest();
        static constexpr char digits[] = "0123456789abcdef";
        HexOnStack out{};
        for (size_t i = 0; i < d.size(); ++i) {
            out.digits[2 * i] = digits[uint8_t(d[i]) >> 4];
            out.digits[2 * i + 1] = digits[uint8_t(d[i]) & 15];
        }
        out.size = 2 * d.size();
        return out;
    }

    std::string param_of(const std::string& authorization, const char* name) {
        auto ch = http::detail::parse_challenges(authorization);
        const std::string* p = ch.empty() ? nullptr : ch[0].param(name);
        return p ? *p : std::string();
    }
}

// MD5 and MD5-sess, the server alone (a request the test makes, its cnonce fixed) and a whole
// exchange (the client's answer to the 401, then the server's check of it): no block freed in
// either window holds HA1's hex, nor, for -sess, the hex of H(user:realm:password) it is made of.
// On 1f77ffb26 the server kept HA1 in std::strings (digest_ha1's, digest_response's and the KD
// input) and so did the client: the counts of the failure message
TEST(HttpAuthDigest_Tests, NoFreedBlockHoldsHa1) {
    {
        // the probe sees a block of the test's own, or this program's operator delete is not the meter's
        FreedHexWatch canary;
        void* block = ::operator new(64);
        auto* volatile p = static_cast<volatile char*>(block);
        for (size_t i = 0; i < 64; ++i) {
            p[i] = "0123456789abcdef"[i % 16];
        }
        ::operator delete(block);
        canary.stop();
        if (FreedHexWatch::blocks_with("0123456789abcdef0123456789abcdef") != 1) {
            GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
        }
    }
    for (auto algorithm : {http::digest_auth::algorithm::md5, http::digest_auth::algorithm::md5_sess}) {
        const bool sess = algorithm == http::digest_auth::algorithm::md5_sess;
        http::server s;
        s.use(http::digest_auth("r", ann_password, {.algorithms = {algorithm}}));
        tracked_ptr authorizations = make_tracked<std::vector<std::string>>();
        tracked_ptr lock = make_tracked<std::mutex>();
        s.route("/me", [authorizations, lock](http::request r, http::response_writer w) {
            std::lock_guard<std::mutex> g(*lock);
            authorizations->push_back(std::string(r.header("Authorization").as_string_view()));
            w.write(r.authenticated_user());
        });
        // the server alone
        auto ask = [&](const sgcl::string& authorization) {
            auto req = http::test_request("GET", "/me");
            if (!authorization.empty()) {
                req.set_header("Authorization", authorization);
            }
            http::response_recorder rec;
            rec.serve(s, req);
            return std::make_pair(rec.status(), rec);
        };
        auto first = ask("");
        ASSERT_EQ(first.first, 401);
        const std::string challenge(first.second.header("WWW-Authenticate").as_string_view());
        const std::string nonce = param_of(challenge, "nonce");
        const std::string opaque = param_of(challenge, "opaque");
        ASSERT_FALSE(nonce.empty());
        DigestInput in;
        in.algorithm = DigestAlgorithm{DigestHash::md5, sess};
        in.user = "ann";
        in.realm = "r";
        in.password = "secret";
        in.method = "GET";
        in.uri = "/me";
        in.nonce = nonce;
        in.cnonce = "0a4f113b";
        in.nc = "00000001";
        in.qop = "auth";
        const sgcl::string authorization("Digest username=\"ann\", realm=\"r\", nonce=\"" + nonce + "\", uri=\"/me\", algorithm=" +
                                         (sess ? "MD5-sess" : "MD5") + ", qop=auth, nc=00000001, cnonce=\"0a4f113b\", opaque=\"" + opaque +
                                         "\", response=\"" + http::detail::digest_response(in) + "\"");
        size_t server_inner = 0;
        size_t server_ha1 = 0;
        {
            FreedHexWatch watch;
            auto ok = ask(authorization);
            watch.stop();
            EXPECT_EQ(ok.first, 200);
            EXPECT_EQ(FreedHexWatch::lost(), 0u);
            const HexOnStack inner = md5_hex_on_stack("ann", "r", "secret");
            const HexOnStack ha1 = sess ? md5_hex_on_stack(inner.view(), nonce, "0a4f113b") : inner;
            server_inner = FreedHexWatch::blocks_with(inner.view());
            server_ha1 = sess ? FreedHexWatch::blocks_with(ha1.view()) : 0;
        }
        EXPECT_EQ(server_inner, 0u) << (sess ? "MD5-sess" : "MD5") << ", the server: blocks freed with H(A1)";
        EXPECT_EQ(server_ha1, 0u) << "MD5-sess, the server: blocks freed with HA1";
        // a whole exchange: the client asks, answers the 401, the server checks the answer
        Running run(s);
        http::client c;
        c.credentials = http::credentials{"ann", "secret"};
        size_t exchange_inner = 0;
        size_t exchange_ha1 = 0;
        {
            FreedHexWatch watch;
            auto r = c.get(run.url("/me"));
            ASSERT_TRUE(r) << text(r.error().message());
            EXPECT_EQ(*r->text(), "ann");
            watch.stop();
            EXPECT_EQ(FreedHexWatch::lost(), 0u);
            std::string sent;
            {
                std::lock_guard<std::mutex> g(*lock);
                ASSERT_EQ(authorizations->size(), 2u);   // the recorder's request, then the client's answer
                sent = authorizations->back();
            }
            const HexOnStack inner = md5_hex_on_stack("ann", "r", "secret");
            const HexOnStack ha1 = sess ? md5_hex_on_stack(inner.view(), param_of(sent, "nonce"), param_of(sent, "cnonce")) : inner;
            exchange_inner = FreedHexWatch::blocks_with(inner.view());
            exchange_ha1 = sess ? FreedHexWatch::blocks_with(ha1.view()) : 0;
        }
        EXPECT_EQ(exchange_inner, 0u) << (sess ? "MD5-sess" : "MD5") << ", the client and the server: blocks freed with H(A1)";
        EXPECT_EQ(exchange_ha1, 0u) << "MD5-sess, the client and the server: blocks freed with HA1";
    }
}

// --- the client ------------------------------------------------------------------------------

TEST(HttpAuthClient_Tests, AgainstPythonsDigestServer) {
    PyDigest py;
    if (py.base.empty()) {
        GTEST_SKIP() << "no python3";
    }
    http::client c;
    c.credentials = http::credentials{"ann", "secret"};
    for (const char* alg : {"MD5", "MD5-sess", "SHA-256", "SHA-256-sess", "SHA-512-256", "SHA-512-256-sess"}) {
        auto r = c.get(sgcl::string(py.base + "/" + alg + "/a?b=c"));
        ASSERT_TRUE(r) << alg << ": " << text(r.error().message());
        EXPECT_EQ(r->status(), 200) << alg;
        EXPECT_EQ(text(*r->text()).substr(0, 7), "ok ann ") << alg;
    }
    // auth-int with a body in memory
    auto posted = c.post(sgcl::string(py.base + "/SHA-256/post"), "text/plain", "a body");
    ASSERT_TRUE(posted) << text(posted.error().message());
    EXPECT_EQ(posted->status(), 200);
    (void)posted->text();
    // stale: the new nonce answered without asking again for the password
    auto stale = c.get(sgcl::string(py.base + "/stale/x"));
    ASSERT_TRUE(stale) << text(stale.error().message());
    EXPECT_EQ(stale->status(), 200);
    (void)stale->text();
    // userhash and a name past ASCII
    http::client jason;
    jason.credentials = http::credentials{"J\xc3\xa4s\xc3\xb8n Doe", "secret"};
    auto hashed = jason.get(sgcl::string(py.base + "/userhash/doe.json"));
    ASSERT_TRUE(hashed) << text(hashed.error().message());
    EXPECT_EQ(hashed->status(), 200);
    EXPECT_EQ(text(*hashed->text()).substr(0, 15), "ok J\xc3\xa4s\xc3\xb8n Doe ");
    auto star = jason.get(sgcl::string(py.base + "/SHA-256/star"));
    ASSERT_TRUE(star) << text(star.error().message());
    EXPECT_EQ(star->status(), 200);
    (void)star->text();
    // Basic when that is what is asked
    auto basic = c.get(sgcl::string(py.base + "/basic/x"));
    ASSERT_TRUE(basic) << text(basic.error().message());
    EXPECT_EQ(basic->status(), 200);
    (void)basic->text();
    // a wrong password: the 401 after one try, not a loop
    http::client wrong;
    wrong.credentials = http::credentials{"ann", "nope"};
    auto refused = wrong.get(sgcl::string(py.base + "/SHA-256/x"));
    ASSERT_TRUE(refused) << text(refused.error().message());
    EXPECT_EQ(refused->status(), 401);
    (void)refused->text();
}

TEST(HttpAuthClient_Tests, SpacesRememberedAndKeptToTheOrigin) {
    tracked_ptr seen = make_tracked<std::vector<std::string>>();
    tracked_ptr lock = make_tracked<std::mutex>();
    http::server s;
    s.use([seen, lock](http::request& r, http::response_writer&) {
        std::lock_guard<std::mutex> g(*lock);
        seen->push_back(text(r.url().path()) + (r.header("Authorization").empty() ? " -" : " auth"));
        return true;
    });
    s.use(http::digest_auth("space", ann_password));
    s.route("/me", [](http::request r, http::response_writer w) { w.write(r.authenticated_user()); });
    Running run(s);
    http::client c;
    c.credentials = http::credentials{"ann", "secret"};
    for (int i : range(3)) {
        (void)i;
        auto r = c.get(run.url("/me"));
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(*r->text(), "ann");
    }
    {
        std::lock_guard<std::mutex> g(*lock);
        const std::vector<std::string> expected = {"/me -", "/me auth", "/me auth", "/me auth"};   // asked once, then sent at once
        EXPECT_EQ(*seen, expected);
    }
    // a request's own credentials win over the client's
    http::request mine("GET", run.url("/me"));
    mine.set_credentials("ann", "secret");
    http::client bare;
    auto own = bare.send(mine);
    ASSERT_TRUE(own) << text(own.error().message());
    EXPECT_EQ(*own->text(), "ann");
    // a redirect to another host does not take the credentials there: the
    // first hop by the name localhost, the client's connections to the
    // address the servers listen on (DESIGN 1482)
    c.dial = sgcl_test::dial_loopback_v4();
    tracked_ptr leaked = make_tracked<std::atomic<int>>(0);
    http::server other;
    other.route("/", [leaked](http::request r, http::response_writer w) {
        if (!r.header("Authorization").empty()) {
            ++*leaked;
        }
        w.add_header("WWW-Authenticate", "Basic realm=\"x\"");
        w.error(401);
    });
    Running elsewhere(other);
    http::server bouncer;
    bouncer.route("/go", [&elsewhere](http::request, http::response_writer w) { w.redirect(elsewhere.url("/")); });
    Running from(bouncer);
    auto bounced = c.get(sgcl_test::named_url("http", "localhost", from.listener.local_endpoint().port(), "/go"));
    ASSERT_TRUE(bounced) << text(bounced.error().message());
    EXPECT_EQ(bounced->status(), 401);   // the other origin's 401, unanswered
    (void)bounced->text();
    EXPECT_EQ(leaked->load(), 0);
}

TEST(HttpAuthClient_Tests, AUrlsUserInfo) {
    http::server s;
    s.use(http::basic_auth("x", [](const sgcl::string& u, string_view p) { return u == "ann" && p == "s3cret"; }));
    s.route("/me", [](http::request r, http::response_writer w) { w.write(r.authenticated_user()); });
    Running run(s);
    http::client c;
    auto r = c.get(sgcl::string("http://ann:s3cret@127.0.0.1:" + std::to_string(run.listener.local_endpoint().port()) + "/me"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(*r->text(), "ann");
}

// DESIGN 408: the client at its ends — a body it cannot send again, a
// challenge of an algorithm it does not have, Basic beside Digest, Digest
// of RFC 2069 (no qop), empty credentials, a default credentials struct
TEST(HttpAuthClient_Tests, Boundaries) {
    tracked_ptr seen = make_tracked<std::vector<std::string>>();
    tracked_ptr lock = make_tracked<std::mutex>();
    http::server s;
    s.route("/both", [seen, lock](http::request r, http::response_writer w) {
        auto a = r.header("Authorization");
        {
            std::lock_guard<std::mutex> g(*lock);
            seen->push_back(text(a).substr(0, 6));
        }
        if (a.empty()) {
            w.add_header("WWW-Authenticate", "Basic realm=\"b\"");
            w.add_header("WWW-Authenticate", "Digest realm=\"b\", qop=\"auth\", algorithm=MD5, nonce=\"n1\"");
            w.error(401);
            return;
        }
        w.write("in");
    });
    s.route("/unknown", [](http::request, http::response_writer w) {
        w.add_header("WWW-Authenticate", "Digest realm=\"u\", qop=\"auth\", algorithm=SHA-1, nonce=\"n\"");
        w.add_header("WWW-Authenticate", "Negotiate");
        w.error(401);
    });
    s.route("/old", [](http::request r, http::response_writer w) {
        // RFC 2069: no qop, the response of HA1:nonce:HA2
        auto ch = http::detail::parse_challenges(r.header("Authorization").as_string_view());
        if (ch.size() == 1 && ch[0].param("response") && !ch[0].param("qop") && !ch[0].param("nc")) {
            DigestInput in;
            in.algorithm = DigestAlgorithm{DigestHash::md5, false};
            in.user = "ann";
            in.realm = "old";
            in.password = "secret";
            in.method = "GET";
            in.uri = "/old";
            in.nonce = "abc";
            if (*ch[0].param("response") == http::detail::digest_response(in)) {
                w.write("old ok");
                return;
            }
        }
        w.add_header("WWW-Authenticate", "Digest realm=\"old\", nonce=\"abc\"");
        w.error(401);
    });
    s.route("/empty", [](http::request r, http::response_writer w) {
        auto b = r.basic_auth();
        if (b && b->user.empty() && b->password.empty()) {
            w.write("empty ok");
            return;
        }
        w.add_header("WWW-Authenticate", "Basic realm=\"e\"");
        w.error(401);
    });
    Running run(s);
    http::client c;
    c.credentials = http::credentials{"ann", "secret"};
    auto both = c.get(run.url("/both"));
    ASSERT_TRUE(both) << text(both.error().message());
    EXPECT_EQ(*both->text(), "in");
    {
        std::lock_guard<std::mutex> g(*lock);
        ASSERT_EQ(seen->size(), 2u);
        EXPECT_EQ((*seen)[1], "Digest");   // Digest chosen over Basic
    }
    auto unknown = c.get(run.url("/unknown"));
    ASSERT_TRUE(unknown) << text(unknown.error().message());
    EXPECT_EQ(unknown->status(), 401);   // nothing of ours offered: the 401
    (void)unknown->text();
    auto old = c.get(run.url("/old"));
    ASSERT_TRUE(old) << text(old.error().message());
    EXPECT_EQ(*old->text(), "old ok");
    http::client nobody;
    nobody.credentials = http::credentials{};
    auto empty = nobody.get(run.url("/empty"));
    ASSERT_TRUE(empty) << text(empty.error().message());
    EXPECT_EQ(*empty->text(), "empty ok");
    // a stream body cannot go again: the 401 is the answer
    http::request streamed("POST", run.url("/both"));
    streamed.set_body(io::reader(make_tracked<io::buffer>(sgcl::string("data"))));
    http::client fresh;
    fresh.credentials = http::credentials{"ann", "secret"};
    auto refused = fresh.send(streamed);
    ASSERT_TRUE(refused) << text(refused.error().message());
    EXPECT_EQ(refused->status(), 401);
    (void)refused->text();
    // a client without credentials: the 401 as it came
    http::client none;
    auto plain = none.get(run.url("/both"));
    ASSERT_TRUE(plain) << text(plain.error().message());
    EXPECT_EQ(plain->status(), 401);
    (void)plain->text();
}
