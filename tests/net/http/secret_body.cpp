//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A request's secret body and a response's secret body (DESIGN 1608):
// request::set_secret_body, secret_body, set_secret_response,
// secret_response and response::secret_text, async_secret_text at their
// boundaries (none set, empty, replaced, a plain body set over it, a NUL in
// it, 1 MiB of it), what goes over the wire (HTTP/1.1 and HTTP/2 by prior
// knowledge, the library's server reading it as any body), the redirects a
// secret body is carried by and those it is not (Q-a1, every status and
// method of the redirect code: a redirect that keeps the method, to
// another host or from https to http, is returned, not followed; a 301,
// 302 or 303 of a method it changes drops the body), the answer's coding
// (identity asked, a program's own Accept-Encoding kept), the limit, a
// second read, and the logic_error of a response read as a secret without
// the mark (Q-b1). The secret bodies' copies are the watch's
// (tests/crypto/net_secret_bodies.cpp), but for the connections' read
// buffers, plain memory the watch does not see: the HTTP/1.1 wire's whole
// room read here after the exchange (Wire::room), on a connection kept in
// the pool, the wire's zeroing where its work ends, where it moves its
// bytes and where it grows (every block it lets go of looked at); the
// HTTP/2 client reader's room looked at after each read, a body read and
// DATA that comes after the stream's reset. Then a secret request body
// under forced partial writes, and the memory a secret body's rooms take
// per byte.
#include <sgcl/async/async.h>
#include <sgcl/async/executor.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/net/connection_state.h>         // ConnImpl: a scripted transport; a socket's descriptor
#include <src/net/http/client_state.h>        // Pool: the pooled connections' wires
#include <src/net/http/detail/h2/transport.h> // the HTTP/2 client reader's room, looked at (read_room_test_hook); WipedBytes
#include <src/net/http/detail/wire_state.h>   // Wire: its room read whole
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <tests/source_root.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <sys/socket.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    // A server of the library on the loopback, plain or over TLS (the test
    // CA's leaf for 127.0.0.1, tests/net/tls_testdata), HTTP/2 by prior
    // knowledge when asked
    struct Running {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Running(http::server s, bool secure = false, bool h2c = false)
        : server(std::move(s)) {
            server.h2c = h2c;
            if (secure) {
                auto l = net::tls::listen("127.0.0.1:0", server_tls());
                EXPECT_TRUE(l.has_value());
                listener = *l;
            } else {
                listener = net::tcp::listen("127.0.0.1:0");
            }
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        string at(std::string_view path, const char* scheme = "http") const {
            return string(std::string(scheme) + "://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + std::string(path));
        }

        static std::string slurp(const char* name) {
            std::ifstream in((source_root() / "tests/net/tls_testdata" / name).string());
            std::stringstream s;
            s << in.rdbuf();
            return s.str();
        }

        static net::tls::config server_tls() {
            net::tls::config c;
            c.identities = {net::tls::identity(string(slurp("ecdsa.pem")), string(slurp("ecdsa.key")).as_span())};
            c.alpn = {string("http/1.1")};
            return c;
        }
    };

    crypto::x509::certificate_pool test_roots() {
        return crypto::x509::certificate_pool::from_pem(string(Running::slurp("ca.pem")));
    }

    // A server that answers with what it read: the method, the body's
    // length, the body, and the request's Accept-Encoding
    http::server echo() {
        http::server s;
        s.route("/", [](http::request req, http::response_writer w) -> async::task<> {
            auto body = co_await req.async_text();   // a handler runs on a worker: never text()'s wait
            const std::string b = body ? text(*body) : std::string("(failed)");
            w.set_header("X-Seen-Encoding", req.header("Accept-Encoding"));
            (void)w.write(string(text(req.method()) + " " + std::to_string(b.size()) + " " + b));
        });
        return s;
    }
}

// None set, empty, set, replaced, cleared by an empty text, a plain body
// set over it and it over a plain body; its reference lives with the
// request; the response mark's default and both settings
TEST(HttpSecretBody_Tests, TheRequestsFormsAtTheirBoundaries) {
    http::request r("POST", "http://127.0.0.1:1/x");
    EXPECT_TRUE(r.secret_body().empty());
    EXPECT_FALSE(r.secret_response());
    r.set_secret_body(std::string_view());
    EXPECT_TRUE(r.secret_body().empty());
    r.set_secret_body("first");
    EXPECT_EQ(r.secret_body().as_string_view(), "first");
    r.set_secret_body(crypto::secret_text("second and longer than the inline sixty-four bytes of a secret_text's storage"));
    EXPECT_EQ(r.secret_body().as_string_view(), "second and longer than the inline sixty-four bytes of a secret_text's storage");
    const http::request same = r;   // a copy is the same request (a handle)
    EXPECT_EQ(same.secret_body().as_string_view(), r.secret_body().as_string_view());
    r.set_secret_body("");
    EXPECT_TRUE(r.secret_body().empty());
    r.set_secret_body("s");
    r.set_body(string("plain"));
    EXPECT_TRUE(r.secret_body().empty()) << "a plain body set over the secret one zeroes it";
    r.set_secret_body(std::string_view("a\0b", 3));
    EXPECT_EQ(r.secret_body().size(), 3u) << "a NUL is a byte of the body";
    r.set_secret_response();
    EXPECT_TRUE(r.secret_response());
    r.set_secret_response(false);
    EXPECT_FALSE(r.secret_response());
}

// The body goes as it was set, over HTTP/1.1 and HTTP/2: short, past the
// in-place size, with a NUL, and 1 MiB; the server reads it as any body,
// with its Content-Length
TEST(HttpSecretBody_Tests, TheBodyGoesWhole) {
    for (const bool h2 : {false, true}) {
        SCOPED_TRACE(h2 ? "HTTP/2" : "HTTP/1.1");
        Running srv(echo(), false, h2);
        http::client web;
        web.h2c = h2;
        for (const size_t size : {size_t(1), size_t(100), size_t(2000), size_t(1) << 20}) {
            std::string body(size, 'b');
            body[0] = 's';
            if (size > 10) {
                body[5] = '\0';
            }
            http::request req("POST", srv.at("/"));
            req.set_secret_body(std::string_view(body));
            auto res = web.send(req);
            ASSERT_TRUE(res) << text(res.error().message());
            auto t = res->text();
            ASSERT_TRUE(t);
            EXPECT_EQ(text(*t), "POST " + std::to_string(size) + " " + body) << size;
        }
        web.close();
    }
}

namespace {
    // A server that sends a redirect: the status and the target the
    // request's X-Status and X-To name (the test's own fields, carried to
    // the next hop and ignored there)
    void redirecting(http::server& s) {
        s.route("/r", [](http::request req, http::response_writer w) {
            w.redirect(req.header("X-To"), std::stoi(text(req.header("X-Status"))));
        });
    }

    // What a target of the redirects saw, in a field of its answer (a
    // HEAD's answer has no body): the method, the body's length, the body
    http::server seeing() {
        http::server s;
        s.route("/", [](http::request req, http::response_writer w) -> async::task<> {
            auto body = co_await req.async_text();   // a handler runs on a worker: never text()'s wait
            const std::string b = body ? text(*body) : std::string("(failed)");
            w.set_header("X-Seen", string(text(req.method()) + " " + std::to_string(b.size()) + " " + b));
            (void)w.write(string("seen"));
        });
        redirecting(s);
        return s;
    }

    enum class Place { same, port, host, downgrade };

    const char* place_name(Place p) {
        switch (p) {
            case Place::same: return "the same host and port";
            case Place::port: return "the same host, another port";
            case Place::host: return "another host";
            default: return "from https to http, the same host";
        }
    }
}

// Q-a1 over every status and method of the redirect code (D1 of the
// review): a redirect that keeps the method (307 and 308 for any method;
// 301, 302 and 303 for GET and HEAD) carries a secret body to the same host
// on any port, and is the response when it goes to another host (localhost
// against 127.0.0.1) or from https to plain http; a 301, 302 or 303 of any
// other method goes on as a GET without the body, to any place. The table
// (status x method x place, what the client does):
//
//              | GET, HEAD                      | POST, PUT, DELETE
//   -----------+--------------------------------+---------------------------
//   301 302 303 | same, port: followed with the  | every place: followed as
//              | body; host, https->http: the   | GET without the body
//              | 3xx is the response            |
//   307 308    | same, port: followed with the body, the method kept;
//              | host, https->http: the 3xx is the response
//
// On 8287087c1 a GET's or a HEAD's secret body followed a 301, 302 or 303
// to another host and from https to http
TEST(HttpSecretBody_Tests, RedirectsCarryTheBodyOnlyToTheSameParty) {
    Running origin(seeing());
    Running other(seeing());
    http::server tls_server;
    redirecting(tls_server);
    Running secure(tls_server, true);
    const std::string other_port = std::to_string(other.listener.local_endpoint().port());
    size_t cases = 0;
    for (const int status : {301, 302, 303, 307, 308}) {
        for (const char* method : {"GET", "HEAD", "POST", "PUT", "DELETE"}) {
            for (const Place place : {Place::same, Place::port, Place::host, Place::downgrade}) {
                SCOPED_TRACE(std::to_string(status) + " " + method + ", " + place_name(place));
                string from = origin.at("/r");
                string to = origin.at("/");
                if (place == Place::port) {
                    to = other.at("/");
                } else if (place == Place::host) {
                    to = string("http://localhost:" + other_port + "/");
                } else if (place == Place::downgrade) {
                    from = secure.at("/r", "https");
                }
                http::client web;
                web.tls.roots = test_roots();
                http::request req(method, from);
                req.set_header("X-Status", string(std::to_string(status)));
                req.set_header("X-To", to);
                req.set_secret_body("form=1");
                auto res = web.send(req);
                ASSERT_TRUE(res) << text(res.error().message());
                const bool keeps_method = status == 307 || status == 308 || std::string_view(method) == "GET" || std::string_view(method) == "HEAD";
                const bool elsewhere = place == Place::host || place == Place::downgrade;
                if (keeps_method && elsewhere) {
                    EXPECT_EQ(res->status(), status) << "a secret body followed to another party";
                    EXPECT_EQ(text(res->header("Location")), text(to));
                    EXPECT_TRUE(res->header("X-Seen").empty());
                } else if (keeps_method) {
                    EXPECT_EQ(res->status(), 200);
                    EXPECT_EQ(text(res->header("X-Seen")), std::string(method) + " 6 form=1") << "the body carried with the method";
                } else {
                    EXPECT_EQ(res->status(), 200);
                    EXPECT_EQ(text(res->header("X-Seen")), "GET 0") << "the body dropped with the method";   // a field's value ends at its last non-space
                }
                res->close();
                web.close();
                ++cases;
            }
        }
    }
    EXPECT_EQ(cases, 100u);
}

// The review's probes of D1, taken over: a GET with a secret body answered
// 302 from https to plain http on the same host, and 301 to another host.
// Red on 8287087c1 (the plain server and the other host saw "GET 6 form=1")
TEST(HttpSecretBody_Tests, AGetsSecretBodyOnA302FromHttpsToHttp) {
    Running plain(echo());
    http::server tls_server;
    const string to_plain = plain.at("/");
    tls_server.route("/down", [to_plain](http::request, http::response_writer w) {
        w.redirect(to_plain, 302);
    });
    Running secure(tls_server, true);
    http::client trusting;
    trusting.tls.roots = test_roots();
    http::request req("GET", secure.at("/down", "https"));
    req.set_secret_body("form=1");
    auto res = trusting.send(req);
    ASSERT_TRUE(res) << text(res.error().message());
    EXPECT_EQ(res->status(), 302);
    EXPECT_NE(text(res->text().value()), "GET 6 form=1") << "a GET's secret body went from https to plain http on a 302";
    trusting.close();
}

TEST(HttpSecretBody_Tests, AGetsSecretBodyOnA301ToAnotherHost) {
    http::server s = echo();
    Running target(echo());
    const string elsewhere = string("http://localhost:" + std::to_string(target.listener.local_endpoint().port()) + "/");
    s.route("/moved", [elsewhere](http::request, http::response_writer w) {
        w.redirect(elsewhere, 301);
    });
    Running first(s);
    http::client web;
    http::request req("GET", first.at("/moved"));
    req.set_secret_body("form=1");
    auto res = web.send(req);
    ASSERT_TRUE(res) << text(res.error().message());
    EXPECT_EQ(res->status(), 301);
    EXPECT_NE(text(res->text().value()), "GET 6 form=1") << "a GET's secret body went to another host on a 301";
    web.close();
}

// A secret response: read whole over both protocols, empty, a second read
// giving what is left (nothing, as text()), past the client's limit
// refused (a declared length and chunked), at the limit read, the identity
// coding asked and a program's own Accept-Encoding kept
TEST(HttpSecretBody_Tests, TheResponsesSecretText) {
    auto make = [] {
        http::server s;
        s.route("/body", [](http::request req, http::response_writer w) {
            w.set_header("X-Seen-Encoding", req.header("Accept-Encoding"));
            (void)w.write(string("{\"access_token\":\"t\"}"));
        });
        s.route("/empty", [](http::request, http::response_writer w) {
            w.set_status(204);
        });
        s.route("/large", [](http::request, http::response_writer w) {
            (void)w.write(string(std::string(1000, 'x')));
        });
        s.route("/chunked", [](http::request, http::response_writer w) -> async::task<> {
            for (int i = 0; i < 10; ++i) {
                (void)w.write(string(std::string(100, 'c')));
                (void)co_await w.async_flush();   // a handler runs on a worker: never flush()'s wait
            }
        });
        return s;
    };
    for (const bool h2 : {false, true}) {
        SCOPED_TRACE(h2 ? "HTTP/2" : "HTTP/1.1");
        Running srv(make(), false, h2);
        http::client web;
        web.h2c = h2;
        {
            http::request req("GET", srv.at("/body"));
            req.set_secret_response();
            auto res = web.send(req);
            ASSERT_TRUE(res) << text(res.error().message());
            EXPECT_EQ(text(res->header("X-Seen-Encoding")), "identity");
            auto t = res->secret_text();
            ASSERT_TRUE(t) << text(t.error().message());
            EXPECT_EQ(t->as_string_view(), "{\"access_token\":\"t\"}");
            auto again = res->secret_text();   // read once: a second read gives what is left, as text() does
            ASSERT_TRUE(again);
            EXPECT_TRUE(again->empty());
        }
        {
            http::request req("GET", srv.at("/body"));
            req.set_header("Accept-Encoding", "br");
            req.set_secret_response();
            auto res = web.send(req);
            ASSERT_TRUE(res);
            EXPECT_EQ(text(res->header("X-Seen-Encoding")), "br") << "the program's own coding kept";
            auto t = res->async_secret_text().wait();
            ASSERT_TRUE(t);
            EXPECT_EQ(t->size(), 20u);
        }
        {
            http::request req("GET", srv.at("/empty"));
            req.set_secret_response();
            auto res = web.send(req);
            ASSERT_TRUE(res);
            auto t = res->secret_text();
            ASSERT_TRUE(t);
            EXPECT_TRUE(t->empty());
        }
        http::client small = web;
        small.max_response_body_bytes = 999;
        for (const char* path : {"/large", "/chunked"}) {
            SCOPED_TRACE(path);
            http::request req("GET", srv.at(path));
            req.set_secret_response();
            auto res = small.send(req);
            ASSERT_TRUE(res);
            auto t = res->secret_text();
            ASSERT_FALSE(t);
            EXPECT_EQ(t.error().code(), net::errc::body_too_large);
        }
        small.max_response_body_bytes = 1000;
        {
            http::request req("GET", srv.at("/large"));
            req.set_secret_response();
            auto res = small.send(req);
            ASSERT_TRUE(res);
            auto t = res->secret_text();
            ASSERT_TRUE(t) << "at the limit";
            EXPECT_EQ(t->size(), 1000u);
        }
        web.close();
    }
}

// Q-b1: a response whose request had no set_secret_response is not read as
// a secret: std::logic_error at the call, the task's form before its task
// is made; the body is still there for text()
TEST(HttpSecretBody_Tests, SecretTextWithoutTheMarkThrows) {
    http::server s;
    s.route("/", [](http::request, http::response_writer w) {
        (void)w.write(string("plain"));
    });
    Running srv(s);
    http::client web;
    auto res = web.get(srv.at("/"));
    ASSERT_TRUE(res);
    EXPECT_THROW((void)res->secret_text(), std::logic_error);
    EXPECT_THROW((void)res->async_secret_text(), std::logic_error);
    EXPECT_EQ(text(res->text().value()), "plain");
    web.close();
}

namespace {
    // Whether the bytes hold the text anywhere
    bool holds(span<const byte> room, std::string_view needle) {
        const std::string_view all(reinterpret_cast<const char*>(room.data()), room.size());
        return all.find(needle) != std::string_view::npos;
    }

    // Whether a wire of the client's pool holds the text in its room
    bool pool_holds(const http::client& web, std::string_view needle, size_t& wires) {
        http::detail::Pool& p = *http::detail::ClientAccess::pool(web);
        std::lock_guard<std::mutex> g(p.lock);
        bool found = false;
        wires = 0;
        for (auto& [key, list] : p.idle) {
            for (auto& x : list) {
                ++wires;
                found = found || holds(x.wire->room(), needle);
            }
        }
        return found;
    }
}

// The HTTP/1.1 connection that carried a secret body goes back to the pool
// with no byte of the body in its buffer: each byte zeroed as it left (the
// body that came with the head, one that came in reads, a chunked one, one
// past the buffer's first room). The control, the same answers without
// set_secret_response, leaves the body that came with the head there: what
// the check sees
TEST(HttpSecretBody_Tests, AKeptConnectionsRoomHoldsNoSecretBody) {
    const std::string token = "tok-3f9a1c77e2b84d05a6c1-of-the-answer";
    http::server s;
    s.route("/small", [token](http::request, http::response_writer w) {
        (void)w.write(string("{\"access_token\":\"" + token + "\"}"));
    });
    s.route("/large", [token](http::request, http::response_writer w) {
        (void)w.write(string("{\"access_token\":\"" + token + "\",\"pad\":\"" + std::string(40000, 'p') + "\"}"));
    });
    s.route("/chunked", [](http::request, http::response_writer w) -> async::task<> {
        // a coroutine captures nothing (its frame would keep the closure by
        // reference): the token's text again
        const std::string token = "tok-3f9a1c77e2b84d05a6c1-of-the-answer";
        (void)w.write(string("{\"access_token\":\"" + token));
        (void)co_await w.async_flush();
        (void)w.write(string("\",\"pad\":\"" + std::string(3000, 'p') + "\"}"));
    });
    Running srv(s);
    for (const char* path : {"/small", "/large", "/chunked"}) {
        for (const bool secret : {true, false}) {
            SCOPED_TRACE(std::string(path) + (secret ? ", secret" : ", the control"));
            http::client web;
            http::request req("GET", srv.at(path));
            if (secret) {
                req.set_secret_response();
            }
            auto res = web.send(req);
            ASSERT_TRUE(res) << text(res.error().message());
            if (secret) {
                auto t = res->secret_text();
                ASSERT_TRUE(t);
                EXPECT_NE(t->as_string_view().find(token), std::string_view::npos);
            } else {
                auto t = res->text();
                ASSERT_TRUE(t);
            }
            size_t wires = 0;
            ASSERT_TRUE(test_wait::eventually([&] {
                (void)pool_holds(web, token, wires);
                return wires == 1;
            })) << "the connection not kept";
            const bool found = pool_holds(web, token, wires);
            if (secret) {
                EXPECT_FALSE(found) << "a byte of the secret body in the pooled connection's buffer";
            } else if (std::string_view(path) == "/small") {
                EXPECT_TRUE(found) << "the control: the body that came with the head stays in the buffer";
            }
            web.close();
        }
    }
}

// The wire's own zeroing, where a body's bytes leave it and where its work
// ends: taken (take_wiping), dropped (consume_wiping), given up
// (drop_wiping), and the whole room at the connection's end (let_go_room),
// a body still buffered with no reader left for it
TEST(HttpSecretBody_Tests, AWiresRoomIsZeroedWhereTheWorkEnds) {
    auto [a, b] = net::connection::in_memory();
    const std::string_view head = "HTTP/1.1 200 OK\r\nContent-Length: 40\r\n\r\n";
    const std::string_view body = "first-part-of-it/second-part-of-the-body";
    {
        http::detail::Wire w(a);
        w.wipe = true;
        w.preload(std::string(head) + std::string(body));
        w.consume(head.size());
        byte out[17];
        EXPECT_EQ(w.take_wiping(span<byte>(out, sizeof out)), 17u);
        EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(out), sizeof out), "first-part-of-it/");
        EXPECT_FALSE(holds(w.room(), "first-part-of-it")) << "taken: zeroed where it lay";
        w.consume_wiping(7);
        EXPECT_FALSE(holds(w.room(), "second-")) << "dropped: zeroed where it lay";
        EXPECT_TRUE(holds(w.room(), "part-of-the-body")) << "what is still buffered is the reader's";
        w.drop_wiping();
        EXPECT_FALSE(holds(w.room(), "part-of-the-body")) << "given up: zeroed";
        EXPECT_EQ(w.buffered(), 0u);
    }
    {
        http::detail::Wire w(a);
        w.wipe = true;
        w.preload(std::string(head) + std::string(body));
        w.consume(head.size() + 5);
        w.let_go_room();
        EXPECT_FALSE(holds(w.room(), "part-of")) << "the connection's end: the whole room zeroed";
        EXPECT_FALSE(holds(w.room(), "HTTP/1.1")) << "the consumed head with it";
        EXPECT_EQ(w.buffered(), 0u);
    }
    {
        // the control: a wire that carried no secret body keeps what it holds
        http::detail::Wire w(a);
        w.preload(std::string(head) + std::string(body));
        w.consume(head.size());
        w.let_go_room();
        EXPECT_TRUE(holds(w.room(), "part-of-the-body"));
    }
    (void)a.close();
    (void)b.close();
}

// The wire's compaction under the mark (Wire::_compact, reached by a
// preload that meets the room's end with bytes still buffered): the
// buffered bytes move to the front and the place they left is zeroed, so
// the room holds the body's bytes once. The control, a wire without the
// mark, keeps the old copy where the move left it: what the count sees
TEST(HttpSecretBody_Tests, AWiresCompactionLeavesNoCopyBehind) {
    const std::string needle = "tok-compact-9b1d44e0c3a2";
    for (const bool wipe : {true, false}) {
        SCOPED_TRACE(wipe ? "marked" : "the control");
        http::detail::Wire w{net::connection()};
        w.wipe = wipe;
        const size_t room = w.capacity();
        std::string first(room, 'f');
        first.replace(room - 60, needle.size(), needle);
        w.preload(first);                    // the room full
        w.consume_wiping(room - 100);        // what was read; the last 100 bytes, the needle among them, still buffered
        ASSERT_EQ(w.buffered(), 100u);
        w.preload("0123456789");             // no room past the end: the buffered bytes moved to the front
        ASSERT_EQ(w.capacity(), room) << "a compaction, not a resize";
        ASSERT_EQ(w.buffered(), 110u);
        const std::string_view all(reinterpret_cast<const char*>(w.room().data()), w.room().size());
        size_t copies = 0;
        for (size_t at = all.find(needle); at != std::string_view::npos; at = all.find(needle, at + 1)) {
            ++copies;
        }
        EXPECT_EQ(copies, wipe ? 1u : 2u) << "the place the buffered bytes left";
        EXPECT_EQ(w.view().substr(40, needle.size()), needle) << "the reader's bytes moved whole";
    }
}

namespace {
    std::atomic<int> resized{0};          // resizes of a marked wire
    std::atomic<int> resized_holding{0};  // of them, those whose block let go of held the needle
    std::atomic<int> resized_plain_holding{0};
    char resize_needle[64];
    size_t resize_needle_size = 0;

    void look_at_let_go_block(const http::detail::Wire& w, span<const byte> block) {
        const bool found = holds(block, std::string_view(resize_needle, resize_needle_size));
        if (w.wipe) {
            ++resized;
            resized_holding += found ? 1 : 0;
        } else {
            resized_plain_holding += found ? 1 : 0;
        }
    }

    void watch_resizes(std::string_view needle) {
        std::memcpy(resize_needle, needle.data(), needle.size());
        resize_needle_size = needle.size();
        resized = 0;
        resized_holding = 0;
        resized_plain_holding = 0;
        http::detail::resize_test_hook.store(&look_at_let_go_block);
    }
}

// The wire's resize under the mark (Wire::_resize, reached by a preload
// past the room): the block let go of is zeroed whole before it goes, the
// buffered bytes copied into the new one. The control, a wire without the
// mark, lets its block go with the bytes in it: what the hook sees
TEST(HttpSecretBody_Tests, AWiresResizeZeroesTheBlockItLetsGo) {
    const std::string needle = "tok-resize-5e7a0d21b9c4";
    watch_resizes(needle);
    for (const bool wipe : {true, false}) {
        SCOPED_TRACE(wipe ? "marked" : "the control");
        http::detail::Wire w{net::connection()};
        w.wipe = wipe;
        const size_t room = w.capacity();
        std::string first(room, 'f');
        first.replace(100, needle.size(), needle);
        w.preload(first);
        w.consume_wiping(50);
        w.preload(std::string(100, 'g'));   // past the room: a new block
        EXPECT_GT(w.capacity(), room);
        EXPECT_EQ(w.view().substr(50, needle.size()), needle) << "the buffered bytes copied";
    }
    http::detail::resize_test_hook.store(nullptr);
    EXPECT_EQ(resized.load(), 1);
    EXPECT_EQ(resized_holding.load(), 0) << "a marked wire's block let go of with the needle in it";
    EXPECT_EQ(resized_plain_holding.load(), 1) << "the control: the hook sees the block's bytes";
}

// --- HTTP/2: the connection's read room ------------------------------------

namespace {
    // The client reader's room looked at after each consume: whether a
    // needle lies there outside the bytes still buffered (a frame not yet
    // whole, which the reader has not consumed)
    struct RoomLook {
        std::atomic<int> calls{0};
        std::atomic<int> outside{0};         // looks that found the first needle outside the buffered bytes
        std::atomic<int> outside_plain{0};   // the second needle (a plain stream's body)
        char needle[64] = {};
        size_t needle_size = 0;
        char plain[64] = {};
        size_t plain_size = 0;
    };
    RoomLook room_look;

    bool outside_buffered(span<const byte> room, size_t begin, size_t buffered, std::string_view needle) {
        if (needle.empty()) {
            return false;
        }
        const std::string_view all(reinterpret_cast<const char*>(room.data()), room.size());
        return all.substr(0, begin).find(needle) != std::string_view::npos || all.substr(begin + buffered).find(needle) != std::string_view::npos;
    }

    void look_at_read_room(const http::detail::Wire& w) {
        const span<const byte> room = w.room();
        const std::string_view v = w.view();
        const size_t begin = size_t(reinterpret_cast<const byte*>(v.data()) - room.data());
        ++room_look.calls;
        if (outside_buffered(room, begin, v.size(), std::string_view(room_look.needle, room_look.needle_size))) {
            ++room_look.outside;
        }
        if (outside_buffered(room, begin, v.size(), std::string_view(room_look.plain, room_look.plain_size))) {
            ++room_look.outside_plain;
        }
    }

    void watch_read_room(std::string_view needle, std::string_view plain = {}) {
        room_look.calls = 0;
        room_look.outside = 0;
        room_look.outside_plain = 0;
        std::memcpy(room_look.needle, needle.data(), needle.size());
        room_look.needle_size = needle.size();
        std::memcpy(room_look.plain, plain.data(), plain.size());
        room_look.plain_size = plain.size();
        http::detail::h2::read_room_test_hook.store(&look_at_read_room);
    }

    void end_read_room_watch() {
        http::detail::h2::read_room_test_hook.store(nullptr);
    }

    // What the raw peer does after the first stream's HEADERS
    enum class Road {
        read,        // the DATA at once; the client reads it by secret_text()
        close,       // the DATA only after the client's RST_STREAM (the response's close())
        too_large,   // a first DATA at once, past the client's limit; the rest after the reset
        timeout,     // the DATA only after the client's reset at its timeout
        mixed,       // the DATA after the reset, with the answer of a second, plain stream
        large,       // three DATA frames of 16 KiB at once, past the reader's first room; the client reads them
    };

    const char* road_name(Road r) {
        switch (r) {
            case Road::read: return "read whole";
            case Road::close: return "late DATA after close()";
            case Road::too_large: return "late DATA after body_too_large";
            case Road::timeout: return "late DATA after a timeout";
            case Road::large: return "three frames of 16 KiB read whole";
            default: return "late DATA beside a plain stream's answer";
        }
    }

    constexpr std::string_view LateNeedle = "tok-7c1e55a09b3d4f6e8a2c-late-data-of-a-secret-body";
    constexpr std::string_view PlainNeedle = "plain-2d9f0e4b17a6-body-of-a-plain-stream";

    constexpr std::string_view LargeNeedle = "tok-large-h2-0f3c9e61d5a8";

    // A DATA frame's payload of 16 KiB (the default SETTINGS_MAX_FRAME_SIZE)
    // with the needle every 3000 bytes, so that every piece of a read holds it
    std::string large_piece() {
        std::string piece(16384, 'q');
        for (size_t at = 0; at + LargeNeedle.size() < piece.size(); at += 3000) {
            piece.replace(at, LargeNeedle.size(), LargeNeedle);
        }
        return piece;
    }

    void frame(std::vector<uint8_t>& out, uint8_t type, uint8_t flags, uint32_t stream, std::string_view payload) {
        out.push_back(uint8_t(payload.size() >> 16));
        out.push_back(uint8_t(payload.size() >> 8));
        out.push_back(uint8_t(payload.size()));
        out.push_back(type);
        out.push_back(flags);
        out.push_back(uint8_t(stream >> 24));
        out.push_back(uint8_t(stream >> 16));
        out.push_back(uint8_t(stream >> 8));
        out.push_back(uint8_t(stream));
        out.insert(out.end(), payload.begin(), payload.end());
    }

    bool write_all(const net::connection& c, const std::vector<uint8_t>& b) {
        return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size())));
    }

    // A raw HTTP/2 peer (prior knowledge, the review's probe taken over):
    // answers the first request's HEADERS with :status 200 and no
    // END_STREAM, then its DATA (the needle at offset 100 of 600 bytes,
    // END_STREAM) and a PING as the road says; done once the PING's ack
    // came, that is once the client fed every frame before it
    struct LatePeer {
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        std::thread t;
        std::atomic<bool> done{false};
        std::atomic<bool> reset_seen{false};
        Road road;

        explicit LatePeer(Road r) : road(r) {
            t = std::thread([this] { run(); });
        }

        ~LatePeer() {
            (void)l.close();
            if (t.joinable()) {
                t.join();
            }
        }

        string url(std::string_view path) const {
            return string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + std::string(path));
        }

        void run() {
            auto c = l.accept();
            if (c) {
                c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(20));
                serve(*c);
                (void)c->close();
            }
        }

        void serve(const net::connection& conn) {
            const net::connection* c = &conn;
            std::vector<uint8_t> in(1 << 16);
            size_t n = 0;
            size_t at = 24;   // past the preface
            std::vector<uint8_t> out;
            frame(out, 4, 0, 0, {});
            if (!write_all(*c, out)) {
                return;
            }
            std::string body(600, 'p');
            body.replace(100, LateNeedle.size(), LateNeedle);
            uint32_t first = 0;
            uint32_t second = 0;
            bool sent = false;
            auto late = [&] {   // the first stream's DATA (and the second's answer), then the PING
                std::vector<uint8_t> o;
                frame(o, 0, 1, first, body);
                if (road == Road::mixed) {
                    frame(o, 1, 4, second, std::string_view("\x88", 1));
                    frame(o, 0, 1, second, PlainNeedle);
                }
                frame(o, 6, 0, 0, std::string_view("latepeer", 8));
                sent = true;
                return write_all(*c, o);
            };
            for (;;) {
                while (n < at + 9 || n < at + 9 + (size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2])) {
                    if (n == in.size()) {
                        return;
                    }
                    auto r = c->read(span<byte>(reinterpret_cast<byte*>(in.data() + n), in.size() - n));
                    if (!r || *r == 0) {
                        return;
                    }
                    n += *r;
                }
                const size_t len = size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2];
                const uint8_t type = in[at + 3];
                const uint8_t flags = in[at + 4];
                const uint32_t stream = (uint32_t(in[at + 5]) << 24 | uint32_t(in[at + 6]) << 16 | uint32_t(in[at + 7]) << 8 | in[at + 8]) & 0x7FFFFFFF;
                at += 9 + len;
                if (type == 4 && !(flags & 1)) {
                    std::vector<uint8_t> o;
                    frame(o, 4, 1, 0, {});
                    if (!write_all(*c, o)) {
                        return;
                    }
                }
                if (type == 1 && (flags & 1)) {
                    if (!first) {
                        first = stream;
                        std::vector<uint8_t> o;
                        frame(o, 1, 4, stream, std::string_view("\x88", 1));
                        if (road == Road::read) {
                            frame(o, 0, 1, stream, body);
                            frame(o, 6, 0, 0, std::string_view("latepeer", 8));
                            sent = true;
                        } else if (road == Road::large) {
                            const std::string piece = large_piece();
                            for (int k = 0; k < 3; ++k) {
                                frame(o, 0, k == 2 ? 1 : 0, stream, piece);
                            }
                            frame(o, 6, 0, 0, std::string_view("latepeer", 8));
                            sent = true;
                        } else if (road == Road::too_large) {
                            frame(o, 0, 0, stream, body);   // past the client's limit: the client resets the stream
                        }
                        if (!write_all(*c, o)) {
                            return;
                        }
                    } else if (!second) {
                        second = stream;
                    }
                }
                if (type == 3 && stream == first) {
                    reset_seen = true;
                }
                if (!sent && reset_seen && (road != Road::mixed || second) && !late()) {
                    return;
                }
                if (type == 6 && (flags & 1)) {
                    done = true;   // the client fed everything up to the PING
                }
            }
        }
    };
}

// D2 of the review: over HTTP/2 the connection that carried a secret
// response zeroes every byte its reader consumed from its read room, so no
// byte of the body lies there outside what is still buffered: read whole
// (the payload delivered to the stream), and DATA that comes after the
// client reset the stream (the response's close(), the body past the
// limit, the client's timeout), which the machine drops without
// delivering, also beside the answer of a second, plain stream of the same
// connection, which pays the zeroing too. Red on 8287087c1 for the late
// roads (the room kept the needle after the stream's reset); a reader that
// zeroes nothing (no mark, or the consume not wiping) fails every road
TEST(HttpSecretBody_Tests, NoByteOfASecretBodyStaysInTheHttp2ReadRoom) {
    for (const Road road : {Road::read, Road::close, Road::too_large, Road::timeout, Road::mixed}) {
        SCOPED_TRACE(road_name(road));
        watch_read_room(LateNeedle, road == Road::mixed ? PlainNeedle : std::string_view());
        {
            LatePeer peer(road);
            http::client web;
            web.h2c = true;
            web.timeout = road == Road::timeout ? std::chrono::milliseconds(300) : std::chrono::milliseconds(20000);
            if (road == Road::too_large) {
                web.max_response_body_bytes = 100;
            }
            http::request req("GET", peer.url("/token"));
            req.set_secret_response();
            auto res = web.send(req);
            ASSERT_TRUE(res) << text(res.error().message());
            if (road == Road::read) {
                auto t = res->secret_text();
                ASSERT_TRUE(t) << text(t.error().message());
                EXPECT_NE(t->as_string_view().find(LateNeedle), std::string_view::npos);
            } else if (road == Road::too_large) {
                auto t = res->secret_text();
                ASSERT_FALSE(t);
                EXPECT_EQ(t.error().code(), net::errc::body_too_large);
            } else if (road == Road::timeout) {
                auto t = res->secret_text();
                ASSERT_FALSE(t);
                EXPECT_TRUE(t.error().is_timeout()) << text(t.error().message());
            } else {
                res->close();   // the body given up: the stream reset
            }
            if (road == Road::mixed) {
                auto plain = web.get(peer.url("/plain"));
                ASSERT_TRUE(plain) << text(plain.error().message());
                auto t = plain->text();
                ASSERT_TRUE(t);
                EXPECT_EQ(text(*t), std::string(PlainNeedle));
            }
            EXPECT_TRUE(test_wait::eventually([&] { return peer.done.load(); })) << "the peer's PING not answered";
            EXPECT_EQ(peer.reset_seen.load(), road != Road::read);
            EXPECT_GT(room_look.calls.load(), 0);
            EXPECT_EQ(room_look.outside.load(), 0) << "bytes of a secret body in the connection's read room";
            if (road == Road::mixed) {
                EXPECT_EQ(room_look.outside_plain.load(), 0) << "the plain stream's bytes zeroed too: the connection is marked";
            }
            web.close();
        }
        end_read_room_watch();
    }
}

// A secret response of three DATA frames of 16 KiB over HTTP/2, read
// whole: each frame is past the reader's first room of 8 KiB and comes
// split across reads, so the room's partial frames move to its front and
// the room grows under the mark (Wire::_compact, Wire::_resize, every
// block let go of looked at); no byte of the body lies in the room outside
// what is buffered, nor in a block the wire let go of
TEST(HttpSecretBody_Tests, ALargeSecretBodyOverHttp2LeavesNoCopyInTheRoom) {
    watch_read_room(LargeNeedle);
    watch_resizes(LargeNeedle);
    {
        LatePeer peer(Road::large);
        http::client web;
        web.h2c = true;
        web.timeout = std::chrono::seconds(20);
        http::request req("GET", peer.url("/large"));
        req.set_secret_response();
        auto res = web.send(req);
        ASSERT_TRUE(res) << text(res.error().message());
        auto t = res->secret_text();
        ASSERT_TRUE(t) << text(t.error().message());
        EXPECT_EQ(t->size(), size_t(3) * 16384);
        EXPECT_TRUE(test_wait::eventually([&] { return peer.done.load(); })) << "the peer's PING not answered";
        web.close();
    }
    end_read_room_watch();
    http::detail::resize_test_hook.store(nullptr);
    EXPECT_GT(room_look.calls.load(), 0);
    EXPECT_EQ(room_look.outside.load(), 0) << "bytes of a secret body in the connection's read room";
    EXPECT_GE(resized.load(), 1) << "the room grew under the mark";
    EXPECT_EQ(resized_holding.load(), 0) << "a block the wire let go of held a byte of the body";
}

// D3 d of the review (its probe taken over, with a control): over
// HTTP/1.1 a secret response given up by close() with its body buffered
// leaves the kept connection's room clean; the control, the same answer
// without the mark, leaves the body there: what the check sees
TEST(HttpSecretBody_Tests, ASecretResponseClosedUnreadOverHttp11) {
    const std::string token = "tok-51d0c2aa93e74b18b7f0-closed-unread";
    http::server s;
    s.route("/small", [token](http::request, http::response_writer w) {
        (void)w.write(string("{\"access_token\":\"" + token + "\"}"));
    });
    Running srv(s);
    for (const bool secret : {true, false}) {
        SCOPED_TRACE(secret ? "secret" : "the control");
        http::client web;
        http::request req("GET", srv.at("/small"));
        if (secret) {
            req.set_secret_response();
        }
        auto res = web.send(req);
        ASSERT_TRUE(res) << text(res.error().message());
        res->close();
        size_t wires = 0;
        ASSERT_TRUE(test_wait::eventually([&] {
            (void)pool_holds(web, token, wires);
            return wires == 1;
        })) << "the connection not kept";
        EXPECT_EQ(pool_holds(web, token, wires), !secret);
        web.close();
    }
}

// --- forced partial writes (RULES 7 "Network writes") ------------------------

namespace {
    // A TCP connection to the endpoint whose send buffer takes 4 KB
    async::task<expected<net::connection, io::error>> dial_small(net::endpoint to, async::stop_token stop) {
        auto conn = co_await net::detail::_co_dial_tcp(to, stop);
        if (conn) {
            int bytes = 4096;
            const int fd = net::detail::ConnectionAccess::impl(*conn).socket_fd();
            if (::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof bytes) != 0) {
                co_return unexpected(io::error(std::error_code(errno, std::generic_category()), "setsockopt", "SO_SNDBUF"));
            }
        }
        co_return conn;
    }

    // A slow peer: its receive buffer 4 KB, it waits 100 ms before its first
    // read and counts what lay there then (less than the request: the
    // client's write met a full buffer and waited), then reads at most 4 KB
    // at a time with a pause of 1 ms after each. It takes one request,
    // HTTP/1.1 (the head to its blank line, the body to its Content-Length)
    // or HTTP/2 by prior knowledge (every window opened to 2^31 - 1 at
    // once, the DATA of stream 1 gathered to its END_STREAM), and answers
    // 200 with an empty body
    struct SlowPeer {
        bool h2;
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        std::thread t;
        std::string body;                    // what came as the request's body
        std::atomic<size_t> at_first{0};     // the bytes there after the pause
        std::atomic<size_t> total{0};        // every byte the request took
        std::atomic<bool> answered{false};

        explicit SlowPeer(bool h) : h2(h) {
            t = std::thread([this] { run(); });
        }

        ~SlowPeer() {
            (void)l.close();
            if (t.joinable()) {
                t.join();
            }
        }

        static bool read_some(const net::connection& c, std::vector<uint8_t>& in, size_t& n) {
            if (n == in.size()) {
                in.resize(in.size() * 2);
            }
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(in.data() + n), std::min<size_t>(4096, in.size() - n)));
            if (!r || *r == 0) {
                return false;
            }
            n += *r;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return true;
        }

        void run() {
            auto c = l.accept();
            if (!c) {
                return;
            }
            c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
            const int fd = net::detail::ConnectionAccess::impl(*c).socket_fd();
            int bytes = 4096;
            (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof bytes);
            std::vector<uint8_t> in(1 << 16);
            size_t n = 0;
            if (h2) {
                std::vector<uint8_t> o;
                const uint8_t window[] = {0, 4, 0x7F, 0xFF, 0xFF, 0xFF};   // SETTINGS_INITIAL_WINDOW_SIZE 2^31 - 1
                frame(o, 4, 0, 0, std::string_view(reinterpret_cast<const char*>(window), sizeof window));
                const uint32_t more = 0x7FFFFFFFu - 65535u;
                const uint8_t update[] = {uint8_t(more >> 24), uint8_t(more >> 16), uint8_t(more >> 8), uint8_t(more)};
                frame(o, 8, 0, 0, std::string_view(reinterpret_cast<const char*>(update), sizeof update));
                if (!write_all(*c, o)) {
                    return;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            for (;;) {   // what lies there after the pause, taken without waiting
                if (n == in.size()) {
                    in.resize(in.size() * 2);
                }
                const ssize_t r = ::recv(fd, in.data() + n, in.size() - n, MSG_DONTWAIT);
                if (r <= 0) {
                    break;
                }
                n += size_t(r);
            }
            at_first = n;
            if (h2 ? serve_h2(*c, in, n) : serve_h1(*c, in, n)) {
                answered = true;
            }
            total = n;
            for (;;) {   // to the client's end
                std::vector<uint8_t> rest(4096);
                size_t k = 0;
                if (!read_some(*c, rest, k)) {
                    break;
                }
            }
            (void)c->close();
        }

        bool serve_h1(const net::connection& c, std::vector<uint8_t>& in, size_t& n) {
            size_t end;
            while ((end = std::string_view(reinterpret_cast<const char*>(in.data()), n).find("\r\n\r\n")) == std::string_view::npos) {
                if (!read_some(c, in, n)) {
                    return false;
                }
            }
            const std::string_view head(reinterpret_cast<const char*>(in.data()), end + 4);
            size_t length = 0;
            if (size_t p = head.find("Content-Length: "); p != std::string_view::npos) {
                for (size_t k = p + 16; k < head.size() && head[k] >= '0' && head[k] <= '9'; ++k) {
                    length = length * 10 + size_t(head[k] - '0');
                }
            }
            while (n < end + 4 + length) {
                if (!read_some(c, in, n)) {
                    return false;
                }
            }
            body.assign(reinterpret_cast<const char*>(in.data()) + end + 4, length);
            const std::string_view ok = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
            return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(ok.data()), ok.size())));
        }

        bool serve_h2(const net::connection& c, std::vector<uint8_t>& in, size_t& n) {
            size_t at = 24;   // past the preface
            for (;;) {
                while (n < at + 9 || n < at + 9 + (size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2])) {
                    if (!read_some(c, in, n)) {
                        return false;
                    }
                }
                const size_t len = size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2];
                const uint8_t type = in[at + 3];
                const uint8_t flags = in[at + 4];
                const uint32_t stream = (uint32_t(in[at + 5]) << 24 | uint32_t(in[at + 6]) << 16 | uint32_t(in[at + 7]) << 8 | in[at + 8]) & 0x7FFFFFFF;
                if (type == 0 && stream == 1) {
                    body.append(reinterpret_cast<const char*>(in.data()) + at + 9, len);   // no padding: the client sends none
                }
                at += 9 + len;
                if (type == 4 && !(flags & 1)) {
                    std::vector<uint8_t> o;
                    frame(o, 4, 1, 0, {});
                    if (!write_all(c, o)) {
                        return false;
                    }
                }
                if ((type == 0 || type == 1) && stream == 1 && (flags & 1)) {
                    std::vector<uint8_t> o;
                    frame(o, 1, 5, 1, std::string_view("\x88", 1));   // :status 200, END_STREAM and END_HEADERS
                    return write_all(c, o);
                }
            }
        }
    };
}

// A secret request body of 1 MiB under forced partial writes over both
// protocols: the client's send buffer of 4 KB, the peer's receive buffer of
// 4 KB and a peer that reads 4 KB at a time with a pause after each, and
// waits 100 ms before its first read (what lay there then, less than the
// request, shows the client's write met a full buffer). The body comes
// whole, byte for byte: HTTP/1.1's head and body written from their
// wiping storage piece by piece (write_head_and_body), HTTP/2's pieces in
// place from the exchange's room, each zeroed once written (the pump)
TEST(HttpSecretBody_Tests, ASecretBodyGoesWholeUnderPartialWrites) {
    std::string body(size_t(1) << 20, '\0');
    for (size_t i = 0; i < body.size(); ++i) {
        body[i] = char('A' + (i * 7 + i / 4093) % 26);   // a different byte at every place of a write
    }
    for (const bool h2 : {false, true}) {
        SCOPED_TRACE(h2 ? "HTTP/2" : "HTTP/1.1");
        SlowPeer peer(h2);
        const net::endpoint to = peer.l.local_endpoint();
        http::client web;
        web.h2c = h2;
        web.timeout = std::chrono::seconds(30);
        web.dial = [to](const net::url&, async::stop_token stop) { return dial_small(to, stop); };
        http::request req("POST", string("http://127.0.0.1:" + std::to_string(to.port()) + "/up"));
        req.set_secret_body(std::string_view(body));
        auto res = web.send(req);
        ASSERT_TRUE(res) << text(res.error().message());
        EXPECT_EQ(res->status(), 200);
        web.close();
        peer.t.join();
        EXPECT_TRUE(peer.answered.load());
        EXPECT_LT(peer.at_first.load(), body.size() / 2) << "the client's write met no full buffer";
        EXPECT_EQ(peer.body.size(), body.size());
        EXPECT_TRUE(peer.body == body) << "the body came whole, byte for byte";
    }
}

// --- memory per unit (RULES 11.3, 12.1) --------------------------------------

namespace {
    // A transport that hands out a script's bytes at most 4 KB a read,
    // never waiting, so that a reader runs on the calling thread (an
    // executor's) and its memory is that thread's to count
    struct Scripted final : net::detail::ConnImpl {
        std::string bytes;   // plain: the test's own
        size_t at = 0;

        explicit Scripted(std::string b) : bytes(std::move(b)) {
        }

        expected<size_t, io::error> raw_read(span<byte> b) override {
            const size_t k = std::min({b.size(), size_t(4096), bytes.size() - at});
            std::memcpy(b.data(), bytes.data() + at, k);
            at += k;
            return k;
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> b) noexcept override {
            co_return raw_read(b);
        }

        expected<size_t, io::error> raw_write(span<const byte> b) override {
            return b.size();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> b) noexcept override {
            co_return b.size();
        }

        expected<void, io::error> close() noexcept override {
            return {};
        }

        bool is_closed() const noexcept override {
            return false;
        }

        expected<void, io::error> close_write() override {
            return {};
        }

        void set_deadline(int, time_point) noexcept override {
        }

        time_point deadline(int) const noexcept override {
            return time_point();
        }

        string describe() const noexcept override {
            return string("scripted");
        }
    };

    // A response's body of n bytes behind a wire over the script, chunked
    // in 4 KB chunks or with its length, read as a secret
    struct SecretRead {
        tracked_ptr<http::detail::Body> body;
    };

    SecretRead secret_read_of(size_t n, bool chunked) {
        std::string wire;
        if (chunked) {
            for (size_t at = 0; at < n; at += 4096) {
                const size_t k = std::min<size_t>(4096, n - at);
                char head[16];
                std::snprintf(head, sizeof head, "%zx\r\n", k);
                wire += head;
                wire.append(k, 's');
                wire += "\r\n";
            }
            wire += "0\r\n\r\n";
        } else {
            wire.append(n, 's');
        }
        tracked_ptr w = make_tracked<http::detail::Wire>(
            net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<Scripted>(std::move(wire)))));
        const http::detail::BodyFraming framing{chunked ? http::detail::Framing::chunked : http::detail::Framing::length, chunked ? 0 : n};
        return SecretRead{make_tracked<http::detail::Body>(w, framing, uint64_t(1) << 30, true)};
    }
}

// response::secret_text()'s room (Body::read_secret), D4 of the review:
// what it holds grows with the body, unmanaged (secret_bytes' blocks of
// operator new), on the reading thread (here an executor's, the calling
// thread). The bounds, derived: with a length the room starts at
// min(length, 64 KiB) and doubles up to the length, so at the last growth
// it holds the old block (at least half the length) and the new one (the
// length): a peak below 2 bytes a byte, and the blocks allocated summing
// below 3 (a geometric series below 2·length, and the length); without one
// (chunked) it starts at 1 KiB and doubles to B, the first power above the
// body (B <= 2n), so the last growth holds B/2 and B: a peak of at most
// 1.5·B <= 3 bytes a byte, and the blocks summing below 2·B <= 4. Sizes
// 100 000 and 400 000 bytes, neither a block's size, both past the first
// room of a length (64 KiB), so that both grow
TEST(HttpSecretBody_Tests, ASecretTextsRoomMemoryLinear) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the meter's operator new is not linked into this program";
    }
    auto read = [](const SecretRead& in) {
        async::executor ex;
        auto r = ex.run(in.body->read_secret());
        return r ? r->size() : size_t(0);
    };
    EXPECT_MEMORY_LINEAR([](size_t n) { return secret_read_of(n, false); }, read,
                         memory_linearity::Options{.n = 100000, .peak_per_unit = 2, .allocated_per_unit = 3, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return secret_read_of(n, true); }, read,
                         memory_linearity::Options{.n = 100000, .peak_per_unit = 3, .allocated_per_unit = 4, .which = memory_linearity::memory::unmanaged});
}

// The HTTP/2 stream's WipedBytes, D4 of the review: the unread bytes of a
// secret body, appended a DATA frame (16 KiB) at a time and none read
// (the window bounds it in the stream; here the body's size). The bounds,
// derived: the room doubles from the first frame's 16 KiB to B, the first
// such block holding the body (B < 2n), so the last growth holds B/2 and B:
// a peak below 3 bytes a byte, and the blocks summing below 2·B < 4.
// Sizes 60 000 and 240 000 bytes
TEST(HttpSecretBody_Tests, AStreamsWipedBytesMemoryLinear) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the meter's operator new is not linked into this program";
    }
    EXPECT_MEMORY_LINEAR([](size_t n) { return std::string(n, 'w'); },
                         [](const std::string& s) {
                             http::detail::h2::WipedBytes w;
                             for (size_t at = 0; at < s.size(); at += 16384) {
                                 w.append(reinterpret_cast<const uint8_t*>(s.data()) + at, std::min<size_t>(16384, s.size() - at));
                             }
                             return w.size();
                         },
                         memory_linearity::Options{.n = 60000, .peak_per_unit = 3, .allocated_per_unit = 4, .which = memory_linearity::memory::unmanaged});
}
