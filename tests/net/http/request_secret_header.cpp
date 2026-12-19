//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// request::set_secret_header and secret_header at their boundaries (RULES
// §7, DESIGN 1347): the forms a value is given in; unset, set, set again
// under another case, set empty; the value never a field (header(),
// headers()); a copy and a moved-from request (a handle: the same request);
// the secret field replacing the program's field of the name, over HTTP/1.1
// and HTTP/2; each name the client writes itself, Authorization and a name
// that is not a token refused at the send over both protocols, the error
// compared whole; a value with CR, LF or NUL refused without the value in
// the message; values of 64, 65 and 40000 bytes (a secret_text's inline
// bytes, its block, past HTTP/2's frame) over both protocols; a redirect
// that keeps it and one that drops it; the client's cache neither serving
// nor storing a request with one; what does not see it: a received
// request's secret_header, the access log and a request_log (the handler's
// request given secret fields of the names they record), a reverse proxy's
// forwarded head (a secret field set on the incoming request), while a
// rewrite's secret field reaches the backend. The server is the library's
// own: what it read is what went (the freed-block watch is
// tests/net/http/secrets_freed.cpp's, the retry tests/net/http/client.cpp's).
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/net/http/http.h>
#include <sgcl/slog/slog.h>
#include <tests/net/http/loopback_dial.h>

#include <atomic>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    // The forms of the pair (RULES 3.17): a view (a literal, a const char*,
    // a string) and a secret_text as itself; noexcept all
    static_assert(requires(http::request& r, const sgcl::string& n, const char* p, const sgcl::string& s, const crypto::secret_text& t, std::string_view v) {
        { r.set_secret_header(n, "x") } -> std::same_as<http::request&>;
        { r.set_secret_header(n, p) } -> std::same_as<http::request&>;
        { r.set_secret_header(n, s) } -> std::same_as<http::request&>;
        { r.set_secret_header(n, v) } -> std::same_as<http::request&>;
        { r.set_secret_header(n, t) } -> std::same_as<http::request&>;
        { std::as_const(r).secret_header(v) } -> std::same_as<const crypto::secret_text&>;
    });
    static_assert(noexcept(std::declval<http::request&>().set_secret_header(std::declval<const sgcl::string&>(), string_view())));
    static_assert(noexcept(std::declval<http::request&>().set_secret_header(std::declval<const sgcl::string&>(), std::declval<const crypto::secret_text&>())));
    static_assert(noexcept(std::declval<const http::request&>().secret_header(string_view())));
    // only a secret_text takes the template: a string is the view's
    template<class S>
    concept TakesAsSecret = requires(http::request& r, const sgcl::string& n, const S& s) { r.template set_secret_header<S>(n, s); };
    static_assert(TakesAsSecret<crypto::secret_text>);
    static_assert(!TakesAsSecret<sgcl::string>);

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // A server answering /me with the X-Api-Token fields it read, joined by
    // '|' ("none" for none), counting the calls; /same redirects to /me;
    // /cached answers fresh for a minute, counted apart
    struct Seen {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<std::atomic<int>> calls = make_tracked<std::atomic<int>>(0);
        tracked_ptr<std::atomic<int>> cached = make_tracked<std::atomic<int>>(0);

        explicit Seen(bool h2 = false) {
            server.h2c = h2;
            server.max_header_bytes = 1 << 20;
            auto calls_ = calls;
            server.route("GET /me", [calls_](http::request r, http::response_writer w) {
                ++*calls_;
                std::string all;
                for (auto& v : r.headers().get_all("X-Api-Token")) {
                    all += (all.empty() ? "" : "|") + std::string(v.as_string_view());
                }
                w.write(sgcl::string(all.empty() ? "none" : all));
            });
            server.route("GET /same", [](http::request, http::response_writer w) {
                w.set_header("Location", "/me");
                w.set_status(302);
            });
            auto cached_ = cached;
            server.route("GET /cached", [cached_](http::request, http::response_writer w) {
                ++*cached_;
                w.set_header("Cache-Control", "max-age=60");
                w.write("cached");
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Seen() {
            server.close();
            (void)serving.wait();
        }

        sgcl::string url(const std::string& path) const {
            return sgcl::string("http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + path);
        }
    };

    std::string body(expected<http::response, io::error> r) {
        if (!r) {
            return "error: " + text(r.error().message());
        }
        auto t = r->text();
        return t ? std::string(t->as_string_view()) : "no body";
    }

    http::client client_of(bool h2) {
        http::client c;
        c.proxy = http::proxy();
        c.h2c = h2;
        return c;
    }

    // The names the client writes itself (set_secret_header.md's list)
    constexpr const char* Reserved[] = {"Host", "Content-Length", "Transfer-Encoding", "Connection", "Keep-Alive", "Proxy-Connection", "TE", "Upgrade"};
}

TEST(HttpRequestSecretHeader, UnsetSetAgainAndEmpty) {
    Seen s;
    http::client c = client_of(false);
    http::request r("GET", s.url("/me"));
    EXPECT_TRUE(r.secret_header("X-Api-Token").empty());
    EXPECT_EQ(body(c.send(r)), "none");
    r.set_secret_header("X-Api-Token", "first");
    EXPECT_TRUE(r.secret_header("X-Api-Token").equals("first"));
    EXPECT_TRUE(r.secret_header("x-api-token").equals("first"));   // the name without case
    EXPECT_EQ(r.header("X-Api-Token"), "");                        // never a field
    EXPECT_FALSE(r.headers().contains("X-Api-Token"));
    EXPECT_EQ(body(c.send(r)), "first");
    EXPECT_EQ(body(c.send(r)), "first");   // a request sent again keeps it
    r.set_secret_header("x-API-token", crypto::secret_text("second"));   // the same name: replaced, one record
    EXPECT_TRUE(r.secret_header("X-Api-Token").equals("second"));
    EXPECT_EQ(body(c.send(r)), "second");
    r.set_secret_header("X-Other", "o");
    EXPECT_TRUE(r.secret_header("X-Other").equals("o"));
    EXPECT_TRUE(r.secret_header("X-Api-Token").equals("second"));
    r.set_secret_header("X-Api-Token", "");   // taken away
    EXPECT_TRUE(r.secret_header("X-Api-Token").empty());
    EXPECT_EQ(body(c.send(r)), "none");
    r.set_secret_header("X-Absent", "");   // empty under a name never set: nothing
    EXPECT_TRUE(r.secret_header("X-Absent").empty());
    EXPECT_TRUE(r.secret_header("").empty());
    EXPECT_TRUE(r.secret_header("X-Other").equals("o"));
}

// A copy and a moved-from request are the same request (a handle of one
// word: a move copies the word)
TEST(HttpRequestSecretHeader, ACopyAndAMovedFromRequestAreTheSameRequest) {
    http::request r("GET", "http://127.0.0.1:1/");
    r.set_secret_header("X-Api-Token", "a");
    http::request copy = r;
    EXPECT_TRUE(copy.secret_header("X-Api-Token").equals("a"));
    copy.set_secret_header("X-Api-Token", "b");
    EXPECT_TRUE(r.secret_header("X-Api-Token").equals("b"));
    http::request moved = std::move(r);
    EXPECT_TRUE(moved.secret_header("X-Api-Token").equals("b"));
    EXPECT_TRUE(r.secret_header("X-Api-Token").equals("b"));   // NOLINT(bugprone-use-after-move): the page defines it
}

// The program's own field beside the secret one: one field, the secret's;
// the program's stays in the request it holds
TEST(HttpRequestSecretHeader, TheSecretReplacesTheProgramsField) {
    for (const bool h2 : {false, true}) {
        Seen s(h2);
        http::client c = client_of(h2);
        http::request r("GET", s.url("/me"));
        r.set_header("X-Api-Token", "plain");
        EXPECT_EQ(body(c.send(r)), "plain") << h2;
        r.set_secret_header("x-api-token", "secret");
        EXPECT_EQ(body(c.send(r)), "secret") << h2;
        EXPECT_EQ(r.header("X-Api-Token"), "plain") << h2;
    }
}

// Each name the client writes itself, Authorization and a name that is not
// a token: invalid_argument at the send, before anything is written, the
// error whole (its op and its text), the value never in it; names without
// case, the message naming the name as given
TEST(HttpRequestSecretHeader, NamesTheClientWritesItselfAreRefused) {
    for (const bool h2 : {false, true}) {
        Seen s(h2);
        http::client c = client_of(h2);
        auto refused = [&](const std::string& name, const std::string& want) {
            http::request r("GET", s.url("/me"));
            r.set_secret_header(sgcl::string(name), "v4lue-n0t-in-the-message");
            auto res = c.send(r);
            ASSERT_FALSE(res) << name;
            EXPECT_EQ(res.error().code(), std::make_error_code(std::errc::invalid_argument)) << name;
            EXPECT_EQ(text(res.error().op()), "send") << name;
            EXPECT_EQ(text(res.error().path()), want) << name;
            EXPECT_EQ(text(res.error().message()).find("v4lue"), std::string::npos) << name;
        };
        for (const char* n : Reserved) {
            refused(n, std::string("invalid secret header: ") + n + " (the client's own)");
            std::string upper = n;
            for (auto& ch : upper) {
                ch = char(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch);
            }
            refused(upper, "invalid secret header: " + upper + " (the client's own)");
        }
        refused("Authorization", "invalid secret header: Authorization (set_authorization)");
        refused("authorization", "invalid secret header: Authorization (set_authorization)");
        refused("Bad Name", "invalid header name: Bad Name");
        refused("X:Colon", "invalid header name: X:Colon");
        EXPECT_EQ(s.calls->load(), 0) << h2;
    }
}

// A value with CR, LF or NUL is refused as a field is: invalid_argument at
// the send, nothing written, the value not in the message
TEST(HttpRequestSecretHeader, AValueWithALineBreakIsRefusedWithoutTheValueInTheMessage) {
    for (const bool h2 : {false, true}) {
        Seen s(h2);
        http::client c = client_of(h2);
        const std::string bads[] = {"t0ken\r\nX-Injected: 1", "t0ken\nb", std::string("t0ken\0b", 7), "t0ken\x7f"};
        for (const std::string& bad : bads) {
            http::request r("GET", s.url("/me"));
            r.set_secret_header("X-Api-Token", std::string_view(bad));
            auto res = c.send(r);
            ASSERT_FALSE(res);
            EXPECT_EQ(res.error().code(), std::make_error_code(std::errc::invalid_argument));
            EXPECT_EQ(text(res.error().path()), "invalid header value: X-Api-Token");
            EXPECT_EQ(text(res.error().message()).find("t0ken"), std::string::npos) << res.error().message();
        }
        EXPECT_EQ(s.calls->load(), 0) << h2;
    }
}

// 64 and 65 bytes (a secret_text's inline bytes and its block), and past
// the peer's 16 KiB frame over HTTP/2: HEADERS and CONTINUATIONs
TEST(HttpRequestSecretHeader, LongValuesGoWhole) {
    for (const bool h2 : {false, true}) {
        Seen s(h2);
        http::client c = client_of(h2);
        for (const size_t n : {size_t(1), size_t(64), size_t(65), size_t(40000)}) {
            std::string v;
            while (v.size() < n) {
                v += char('a' + v.size() % 26);
            }
            http::request r("GET", s.url("/me"));
            r.set_secret_header("X-Api-Token", v);
            EXPECT_EQ(body(c.send(r)), v) << h2 << " " << n;
        }
    }
}

// A redirect to the same host keeps it; to another host (localhost is not
// 127.0.0.1, nor under it) it is dropped, as the request's own
// Authorization is; the request's own copy stays the program's
TEST(HttpRequestSecretHeader, ARedirectKeepsItOnTheSameHostAndDropsItElsewhere) {
    Seen s;
    http::client c = client_of(false);
    c.dial = sgcl_test::dial_loopback_v4();   // localhost by its name, the connection to the address s listens on (DESIGN 1482)
    http::request same("GET", s.url("/same"));
    same.set_secret_header("X-Api-Token", "kept");
    EXPECT_EQ(body(c.send(same)), "kept");
    http::server hop;
    const std::string target = std::string(sgcl_test::named_url("http", "localhost", s.listener.local_endpoint().port(), "/me").as_string_view());
    hop.route("GET /away", [target](http::request, http::response_writer w) {
        w.set_header("Location", sgcl::string(target));
        w.set_status(302);
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(hop.async_serve(l));
    http::request away("GET", sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/away"));
    away.set_secret_header("X-Api-Token", "dropped");
    EXPECT_EQ(body(c.send(away)), "none");
    EXPECT_TRUE(away.secret_header("X-Api-Token").equals("dropped"));
    hop.close();
    (void)serving.wait();
}

// A request with a secret field is neither served from the client's cache
// nor stored in it: each goes to the server, the cache stays empty, and a
// request without one is then a miss
TEST(HttpRequestSecretHeader, TheCacheNeitherServesNorStoresIt) {
    for (const bool h2 : {false, true}) {
        Seen s(h2);
        http::client c = client_of(h2);
        c.cache = http::cache();
        for (int i = 0; i < 2; ++i) {
            http::request r("GET", s.url("/cached"));
            r.set_secret_header("X-Api-Token", "t");
            auto res = c.send(r);
            ASSERT_TRUE(res);
            EXPECT_EQ(res->from_cache(), http::response::cache_status::none) << h2;
            EXPECT_EQ(body(std::move(res)), "cached");
        }
        EXPECT_EQ(s.cached->load(), 2) << h2;
        EXPECT_EQ(c.cache->size(), 0u) << h2;
        // a fresh answer stored for a plain request is not served to one with a secret field
        auto plain = c.get(s.url("/cached"));
        ASSERT_TRUE(plain);
        EXPECT_EQ(plain->from_cache(), http::response::cache_status::miss) << h2;
        EXPECT_EQ(body(std::move(plain)), "cached");
        http::request r("GET", s.url("/cached"));
        r.set_secret_header("X-Api-Token", "t");
        auto res = c.send(r);
        ASSERT_TRUE(res);
        EXPECT_EQ(res->from_cache(), http::response::cache_status::none) << h2;
        EXPECT_EQ(body(std::move(res)), "cached");
        EXPECT_EQ(s.cached->load(), 4) << h2;
    }
}

namespace {
    // The attribute of a kept record, by key; "<none>" without it
    std::string attribute(const slog::record& r, std::string_view key) {
        for (auto a : r) {
            if (std::string_view(a.key().data(), a.key().size()) == key) {
                auto t = a.value().text();
                return std::string(t.data(), t.size());
            }
        }
        return "<none>";
    }
}

// What a server's records read is the received head: a received request's
// secret_header is empty (the field that came is header()'s); a handler
// that sets secret fields of the names the access log and a request_log
// record (User-Agent, X-Request-ID) changes neither record, over HTTP/1.1
// and HTTP/2
TEST(HttpRequestSecretHeader, TheServersRecordsReadTheHeadAlone) {
    for (const bool h2 : {false, true}) {
        slog::memory kept;
        slog::memory hooked;
        http::server srv;
        srv.h2c = h2;
        srv.access_log(slog::logger(kept));
        srv.use(http::request_log(slog::logger(hooked)));
        srv.route("GET /r", [](http::request r, http::response_writer w) {
            const bool none = r.secret_header("X-Api-Token").empty() && r.header("X-Api-Token") == "came-as-a-field";
            r.set_secret_header("User-Agent", "s3cret-agent");
            r.set_secret_header("X-Request-ID", "s3cret-id");
            w.write(none ? "none" : "seen");
        });
        auto l = *net::tcp::listen("127.0.0.1:0");
        auto serving = async::spawn(srv.async_serve(l));
        http::client c = client_of(h2);
        http::request r("GET", sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/r"));
        r.set_header("User-Agent", "plain-agent");
        r.set_header("X-Request-ID", "plain-id");
        r.set_secret_header("X-Api-Token", "came-as-a-field");
        EXPECT_EQ(body(c.send(r)), "none") << h2;
        ASSERT_TRUE(test_wait::eventually([&] { return kept.size() >= 1 && hooked.size() >= 1; }));
        for (const slog::memory* m : {&kept, &hooked}) {
            auto records = m->records();
            ASSERT_EQ(records.size(), 1u);
            EXPECT_EQ(attribute(records[0], "user_agent"), "plain-agent") << h2;
            EXPECT_EQ(attribute(records[0], "request_id"), "plain-id") << h2;
        }
        // through the recorder too (test_request: a request as a server hands it)
        http::response_recorder rec;
        auto t = http::test_request("GET", "/r");
        t.set_header("X-Api-Token", "came-as-a-field");
        rec.serve(srv, t);
        EXPECT_EQ(rec.body(), "none");
        auto records = hooked.records();
        ASSERT_EQ(records.size(), 2u);
        EXPECT_EQ(attribute(records[1], "user_agent"), "") << h2;   // test_request sets no User-Agent: the record's empty one
        EXPECT_EQ(attribute(records[1], "request_id"), "<none>") << h2;
        srv.close();
        (void)serving.wait();
    }
}

// A reverse proxy forwards the incoming request's fields: a secret field
// set on it (by a handler before the proxy) is none of them and does not
// reach the backend; a secret field the rewrite sets on the outgoing
// request does, once (DESIGN 1347)
TEST(HttpRequestSecretHeader, AReverseProxyForwardsTheRewritesSecretFieldsAlone) {
    http::test_server backend([](http::request r, http::response_writer w) {
        std::string all;
        for (const char* n : {"X-Mid", "X-Backend-Key"}) {
            all += std::string(n) + "=";
            for (auto& v : r.headers().get_all(n)) {
                all += std::string(v.as_string_view()) + ";";
            }
            all += "|";
        }
        w.write(sgcl::string(all));
    });
    http::reverse_proxy::options o;
    o.rewrite = [](http::request& out, const http::request& in) {
        EXPECT_TRUE(in.secret_header("X-Backend-Key").empty());
        out.set_secret_header("X-Backend-Key", "k3y");
    };
    http::reverse_proxy proxy(backend.url(), o);
    http::server front;
    front.route("/", [proxy](http::request r, http::response_writer w) -> async::task<> {
        r.set_secret_header("X-Mid", "m1d");
        co_await proxy(r, w);
    });
    http::test_server f(front);
    http::client c = client_of(false);
    EXPECT_EQ(body(c.get(f.url() + sgcl::string("/x"))), "X-Mid=|X-Backend-Key=k3y;|");
    f.close();
    backend.close();
}
