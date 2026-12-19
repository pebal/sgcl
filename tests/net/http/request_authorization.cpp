//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// request::set_authorization, set_bearer_token and authorization() at their
// boundaries (RULES §7, DESIGN 1033): the forms a value is given in; unset,
// set, set twice, set empty; the value never a field; one Authorization
// sent when the program also set the field; a copy and a moved-from request
// (a handle: the same request); a request sent twice; the request's own
// value against the client's credentials (no challenge loop); a redirect to
// the same host (kept) and to another (dropped); a value with CR or LF
// refused without the value in the message; values of 64 and 65 bytes (a
// secret_text's inline storage and its block); over HTTP/2 a value past
// the peer's frame size (HEADERS and CONTINUATIONs, in place). The server
// is the library's own: what it read is what went (the freed-block watch
// is tests/net/http/secrets_freed.cpp's).
#include <tests/types.h>
#include <sgcl/net/http/http.h>
#include <tests/net/http/loopback_dial.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    // The forms of the pair (RULES 3.17): a view (a literal, a const char*,
    // a string) and a secret_text as itself; noexcept both
    static_assert(requires(http::request& r, const char* p, const sgcl::string& s, const crypto::secret_text& t, std::string_view v) {
        { r.set_authorization("Bearer x") } -> std::same_as<http::request&>;
        { r.set_authorization(p) } -> std::same_as<http::request&>;
        { r.set_authorization(s) } -> std::same_as<http::request&>;
        { r.set_authorization(v) } -> std::same_as<http::request&>;
        { r.set_authorization(t) } -> std::same_as<http::request&>;
        { r.set_bearer_token("x") } -> std::same_as<http::request&>;
        { r.set_bearer_token(t) } -> std::same_as<http::request&>;
        { r.authorization() } -> std::same_as<const crypto::secret_text&>;
    });
    static_assert(noexcept(std::declval<http::request&>().set_authorization(std::declval<const crypto::secret_text&>())));
    static_assert(noexcept(std::declval<http::request&>().set_authorization(string_view())));
    static_assert(noexcept(std::declval<http::request&>().set_bearer_token(std::declval<const crypto::secret_text&>())));
    static_assert(noexcept(std::declval<const http::request&>().authorization()));
    // only a secret_text takes the template: a string is the view's
    template<class S>
    concept TakesAsSecret = requires(http::request& r, const S& s) { r.template set_authorization<S>(s); };
    static_assert(TakesAsSecret<crypto::secret_text>);
    static_assert(!TakesAsSecret<sgcl::string>);

    // A server that answers each request with the Authorization fields it read, joined by '|', and counts them
    struct Seen {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<std::atomic<int>> calls = make_tracked<std::atomic<int>>(0);

        explicit Seen(bool h2 = false) {
            server.h2c = h2;
            server.max_header_bytes = 1 << 20;
            auto calls_ = calls;
            server.route("GET /me", [calls_](http::request r, http::response_writer w) {
                ++*calls_;
                std::string all;
                for (auto& v : r.headers().get_all("Authorization")) {
                    all += (all.empty() ? "" : "|") + std::string(v.as_string_view());
                }
                w.write(sgcl::string(all.empty() ? "none" : all));
            });
            server.route("GET /same", [](http::request, http::response_writer w) {
                w.set_header("Location", "/me");
                w.set_status(302);
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Seen() {
            server.close();
            (void)serving.wait();
        }

        sgcl::string url(const std::string& host, const std::string& path) const {
            return sgcl::string("http://" + host + ":" + std::to_string(listener.local_endpoint().port()) + path);
        }

        sgcl::string url(const std::string& path) const {
            return url("127.0.0.1", path);
        }
    };

    std::string body(expected<http::response, io::error> r) {
        if (!r) {
            return "error: " + std::string(r.error().message().as_string_view());
        }
        auto t = r->text();
        return t ? std::string(t->as_string_view()) : "no body";
    }
}

TEST(HttpRequestAuthorization, UnsetSetTwiceAndEmpty) {
    Seen s;
    http::client c;
    http::request r("GET", s.url("/me"));
    EXPECT_TRUE(r.authorization().empty());
    EXPECT_EQ(body(c.send(r)), "none");
    r.set_authorization("Bearer first");
    EXPECT_TRUE(r.authorization().equals("Bearer first"));
    EXPECT_EQ(r.header("Authorization"), "");   // not a field
    EXPECT_FALSE(r.headers().contains("Authorization"));
    EXPECT_EQ(body(c.send(r)), "Bearer first");
    EXPECT_EQ(body(c.send(r)), "Bearer first");   // a request sent again keeps it
    r.set_authorization(crypto::secret_text("Bearer second"));
    EXPECT_EQ(body(c.send(r)), "Bearer second");
    r.set_authorization("");   // taken away
    EXPECT_TRUE(r.authorization().empty());
    EXPECT_EQ(body(c.send(r)), "none");
    r.set_bearer_token("tok");
    EXPECT_TRUE(r.authorization().equals("Bearer tok"));
    EXPECT_EQ(body(c.send(r)), "Bearer tok");
    r.set_bearer_token(crypto::secret_text("tok2"));
    EXPECT_EQ(body(c.send(r)), "Bearer tok2");
    r.set_bearer_token("");
    EXPECT_TRUE(r.authorization().empty());
    // set_basic_auth writes the same secret, basic_auth() reads it
    r.set_basic_auth("ann", "pa:ss");
    EXPECT_TRUE(r.authorization().equals("Basic YW5uOnBhOnNz"));   // RFC 4648 of "ann:pa:ss", by hand
    auto back = r.basic_auth();
    ASSERT_TRUE(back);
    EXPECT_EQ(back->user, "ann");
    EXPECT_TRUE(back->password.equals("pa:ss"));
    EXPECT_EQ(body(c.send(r)), "Basic YW5uOnBhOnNz");
}

// The program's own field beside the secret: one Authorization, the
// secret's (RFC 9110 §11.6.2); the field alone goes as before
TEST(HttpRequestAuthorization, TheSecretReplacesTheProgramsField) {
    for (const bool h2 : {false, true}) {
        Seen s(h2);
        http::client c;
        c.h2c = h2;
        http::request r("GET", s.url("/me"));
        r.set_header("Authorization", "Plain field");
        EXPECT_EQ(body(c.send(r)), "Plain field") << h2;
        r.set_authorization("Bearer secret");
        EXPECT_EQ(body(c.send(r)), "Bearer secret") << h2;
        EXPECT_EQ(r.header("Authorization"), "Plain field") << h2;   // the field stays the program's
    }
}

// A copy and a moved-from request are the same request (a handle of one
// word: a move copies the word)
TEST(HttpRequestAuthorization, ACopyAndAMovedFromRequestAreTheSameRequest) {
    http::request r("GET", "http://127.0.0.1:1/");
    r.set_authorization("Bearer a");
    http::request copy = r;
    EXPECT_TRUE(copy.authorization().equals("Bearer a"));
    copy.set_authorization("Bearer b");
    EXPECT_TRUE(r.authorization().equals("Bearer b"));
    http::request moved = std::move(r);
    EXPECT_TRUE(moved.authorization().equals("Bearer b"));
    EXPECT_TRUE(r.authorization().equals("Bearer b"));   // NOLINT(bugprone-use-after-move): the page defines it
}

// The request's own value wins over the client's credentials: sent at
// once, and a 401 to it is the answer (no answer with the client's Basic)
TEST(HttpRequestAuthorization, TheRequestsOwnWinsOverTheClientsCredentials) {
    http::server srv;
    tracked_ptr calls = make_tracked<std::atomic<int>>(0);
    srv.route("GET /me", [calls](http::request r, http::response_writer w) {
        ++*calls;
        w.set_header("WWW-Authenticate", "Basic realm=\"r\"");
        w.set_header("X-Seen", r.header("Authorization"));
        w.set_status(401);
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    http::client c;
    c.credentials = http::credentials{sgcl::string("ann"), crypto::secret_text("pw")};
    http::request r("GET", sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/me"));
    r.set_authorization("Bearer own");
    auto res = c.send(r);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status(), 401);
    EXPECT_EQ(res->header("X-Seen"), "Bearer own");
    EXPECT_EQ(calls->load(), 1);
    (void)res->text();
    srv.close();
    (void)serving.wait();
}

// A redirect to the same host keeps it; to another host (localhost is not
// 127.0.0.1, nor under it) it is dropped, as the request's own
// Authorization field is
TEST(HttpRequestAuthorization, ARedirectKeepsItOnTheSameHostAndDropsItElsewhere) {
    Seen s;
    http::client c;
    c.dial = sgcl_test::dial_loopback_v4();   // localhost by its name, the connection to the address s listens on (DESIGN 1482)
    http::request same("GET", s.url("/same"));
    same.set_authorization("Bearer kept");
    EXPECT_EQ(body(c.send(same)), "Bearer kept");
    http::server hop;
    const std::string target = std::string(sgcl_test::named_url("http", "localhost", s.listener.local_endpoint().port(), "/me").as_string_view());
    hop.route("GET /away", [target](http::request, http::response_writer w) {
        w.set_header("Location", sgcl::string(target));
        w.set_status(302);
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(hop.async_serve(l));
    http::request away("GET", sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/away"));
    away.set_authorization("Bearer dropped");
    EXPECT_EQ(body(c.send(away)), "none");
    EXPECT_TRUE(away.authorization().equals("Bearer dropped"));   // the request's own copy is the program's
    hop.close();
    (void)serving.wait();
}

// A value with CR, LF or NUL is refused as a field is: invalid_argument at
// the send, nothing written, the value not in the message
TEST(HttpRequestAuthorization, AValueWithALineBreakIsRefusedWithoutTheValueInTheMessage) {
    Seen s;
    http::client c;
    const std::string bads[] = {"Bearer a\r\nX-Injected: 1", "Bearer a\nb", std::string("Bearer a\0b", 10)};
    for (const std::string& bad : bads) {
        http::request r("GET", s.url("/me"));
        r.set_authorization(std::string_view(bad));
        auto res = c.send(r);
        ASSERT_FALSE(res);
        EXPECT_EQ(res.error().code(), std::make_error_code(std::errc::invalid_argument));
        EXPECT_EQ(std::string(res.error().message().as_string_view()).find("Bearer a"), std::string::npos) << res.error().message();
    }
    EXPECT_EQ(s.calls->load(), 0);
}

// 64 and 65 bytes (a secret_text's inline bytes and its block), and over
// HTTP/2 a value past the peer's 16 KiB frame: HEADERS and CONTINUATIONs,
// their payloads in place
TEST(HttpRequestAuthorization, LongValuesGoWhole) {
    for (const bool h2 : {false, true}) {
        Seen s(h2);
        http::client c;
        c.h2c = h2;
        for (const size_t n : {size_t(64), size_t(65), size_t(40000)}) {
            std::string v = "Bearer ";
            while (v.size() < n) {
                v += char('a' + v.size() % 26);
            }
            http::request r("GET", s.url("/me"));
            r.set_authorization(v);
            EXPECT_EQ(body(c.send(r)), v) << h2 << " " << n;
        }
    }
}
