//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The second batch of middlewares: security_headers (the defaults, each
// option, HSTS over TLS only, a handler's own header winning), timeout (a
// handler in time copied whole, one late answered 503 and its stop
// requested, its later writes kept from the client, a throw coming out, over
// a server), real_ip (X-Forwarded-For, or Forwarded or a field of the
// program's when named, read from the right through trusted proxies, one
// field only and none other when it is missing, "unknown" and
// obfuscated names, IPv6 with ports, an untrusted peer left as it came).
// Through a response recorder and servers on the loopback.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/source_root.h>
#include <sgcl/net/http/http.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    void hello(http::request, http::response_writer w) {
        w.write("hello");
    }

    http::response_recorder serve(const http::server& s, const char* target = "/") {
        http::response_recorder rec;
        rec.serve(s, http::test_request("GET", target));
        return rec;
    }
}

// --- security_headers ------------------------------------------------------------------------

TEST(HttpSecurityHeaders_Tests, Defaults) {
    http::server s;
    s.use(http::security_headers());
    s.route("/hello", hello);
    s.route("/own", [](http::request, http::response_writer w) {
        w.set_header("X-Frame-Options", "SAMEORIGIN");
        w.set_header("Content-Security-Policy", "default-src *");
        w.write("own");
    });
    auto rec = serve(s, "/hello");
    EXPECT_EQ(rec.body(), "hello");
    EXPECT_EQ(rec.header("Content-Security-Policy"), "default-src 'self'; base-uri 'self'; frame-ancestors 'none'; object-src 'none'");
    EXPECT_EQ(rec.header("X-Frame-Options"), "DENY");
    EXPECT_EQ(rec.header("X-Content-Type-Options"), "nosniff");
    EXPECT_EQ(rec.header("Referrer-Policy"), "strict-origin-when-cross-origin");
    EXPECT_EQ(rec.header("Cross-Origin-Opener-Policy"), "same-origin");
    EXPECT_EQ(rec.header("Cross-Origin-Resource-Policy"), "same-origin");
    EXPECT_EQ(rec.header("Cross-Origin-Embedder-Policy"), "");
    EXPECT_EQ(rec.header("Permissions-Policy"), "");
    EXPECT_EQ(rec.header("Strict-Transport-Security"), "");   // plain HTTP
    // a handler's own value wins
    auto own = serve(s, "/own");
    EXPECT_EQ(own.header("X-Frame-Options"), "SAMEORIGIN");
    EXPECT_EQ(own.header("Content-Security-Policy"), "default-src *");
    EXPECT_EQ(own.headers().get_all("X-Frame-Options").size(), 1u);
    // on an error answer too
    auto missing = serve(s, "/nothing");
    EXPECT_EQ(missing.status(), 404);
    EXPECT_EQ(missing.header("X-Content-Type-Options"), "nosniff");
}

TEST(HttpSecurityHeaders_Tests, Options) {
    http::security_headers::options o;
    o.content_security_policy = "";
    o.frame_options = "";
    o.content_type_nosniff = false;
    o.referrer_policy = "no-referrer";
    o.cross_origin_opener_policy = "";
    o.cross_origin_embedder_policy = "require-corp";
    o.cross_origin_resource_policy = "";
    o.permissions_policy = "camera=(), microphone=()";
    http::server s;
    s.route("/", http::security_headers(o).wrap(hello));
    s.route("/plain", hello);
    auto rec = serve(s);
    EXPECT_EQ(rec.header("Content-Security-Policy"), "");
    EXPECT_EQ(rec.header("X-Frame-Options"), "");
    EXPECT_EQ(rec.header("X-Content-Type-Options"), "");
    EXPECT_EQ(rec.header("Referrer-Policy"), "no-referrer");
    EXPECT_EQ(rec.header("Cross-Origin-Embedder-Policy"), "require-corp");
    EXPECT_EQ(rec.header("Permissions-Policy"), "camera=(), microphone=()");
    EXPECT_EQ(serve(s, "/plain").header("Referrer-Policy"), "");   // wrap: its route alone
}

// HSTS: over TLS only, with its parameters
TEST(HttpSecurityHeaders_Tests, HstsOverTls) {
    struct Case {
        duration age;
        bool subdomains;
        bool preload;
        const char* want;
    };
    for (Case k : {Case{std::chrono::hours(24 * 365), true, false, "max-age=31536000; includeSubDomains"},
                   Case{std::chrono::seconds(60), false, true, "max-age=60; preload"}, Case{std::chrono::seconds(1), false, false, "max-age=1"},
                   Case{duration::zero(), true, true, ""}}) {
        SCOPED_TRACE(k.want);
        http::security_headers::options o;
        o.hsts_max_age = k.age;
        o.hsts_include_subdomains = k.subdomains;
        o.hsts_preload = k.preload;
        http::server s;
        s.use(http::security_headers(o));
        s.route("/", hello);
        http::test_server::options to;
        to.tls = true;
        http::test_server tls(s, to);
        auto r = tls.client().get(tls.url() + "/");
        ASSERT_TRUE(r) << text(r.error().message());
        EXPECT_EQ(r->header("Strict-Transport-Security"), k.want);
        EXPECT_EQ(r->header("X-Frame-Options"), "DENY");
        (void)r->text();
        http::test_server plain(s);
        auto p = plain.client().get(plain.url() + "/");
        ASSERT_TRUE(p);
        EXPECT_EQ(p->header("Strict-Transport-Security"), "");
        (void)p->text();
    }
}

// --- timeout ---------------------------------------------------------------------------------

// the handlers answer at once: the timeouts of 30 s are nets (RULES,
// tests under load), not measures (they were 5 s)
TEST(HttpTimeout_Tests, InTime) {
    http::server s;
    s.route("/plain", http::timeout(30s).wrap([](http::request, http::response_writer w) {
        w.set_status(201);
        w.add_header("X-A", "1");
        w.add_header("X-A", "2");
        w.write("plain");
    }));
    s.route("/task", http::timeout(30s).wrap([](http::request r, http::response_writer w) -> async::task<> {
        w.set_header("Content-Type", "text/x-test");
        w.write("a");
        (void)co_await w.async_flush();   // nothing goes before the end
        w.write(*co_await r.async_text());
        w.trailers().set("X-Sum", "3");
    }));
    s.route("/throws", http::timeout(30s).wrap([](http::request, http::response_writer) -> async::task<> {
        throw std::runtime_error("bad");
        co_return;
    }));
    auto p = serve(s, "/plain");
    EXPECT_EQ(p.status(), 201);
    EXPECT_EQ(p.body(), "plain");
    ASSERT_EQ(p.headers().get_all("X-A").size(), 2u);
    http::response_recorder t;
    t.serve(s, http::test_request("POST", "/task", "bc"));
    EXPECT_EQ(t.status(), 200);
    EXPECT_EQ(t.body(), "abc");
    EXPECT_EQ(t.header("Content-Type"), "text/x-test");
    EXPECT_EQ(t.flushes(), 0);
    EXPECT_EQ(t.trailers().get("X-Sum"), "3");
    http::response_recorder th;
    EXPECT_THROW(th.serve(s, http::test_request("GET", "/throws")), std::runtime_error);
}

TEST(HttpTimeout_Tests, Late) {
    tracked_ptr stopped = make_tracked<std::atomic<int>>(0);
    tracked_ptr ended = make_tracked<std::atomic<int>>(0);
    http::server s;
    auto slow = [stopped, ended](http::request r, http::response_writer w) -> async::task<> {
        w.write("partial");
        bool stop = false;
        co_await async::select(r.stop().on_stop([&stop] { stop = true; }), async::timeout(sgcl::clock::now() + 60 * second, [] {}));
        if (stop) {
            ++*stopped;
        }
        w.write(" late");   // into the handler's own buffer: never reaches the client
        ++*ended;
    };
    s.route("/slow", http::timeout(100ms, "too slow").wrap(slow));
    s.route("/default", http::timeout(50ms).wrap(slow));
    auto start = std::chrono::steady_clock::now();
    auto rec = serve(s, "/slow");
    auto took = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(rec.status(), 503);
    EXPECT_EQ(rec.body(), "too slow\n");
    // the answer at the timeout, not at the handler's own end 60 s on: the
    // 503 and its body tell it (the handler's end would be 200 "partial
    // late"); the bound of 30 s is a net between the 0.1 s with a loaded
    // machine's delay and that end, not a measure (RULES, tests under
    // load; it was 15 s, and 3 s against 5 s before)
    EXPECT_LT(took, 30s);
    (void)test_wait::eventually([&] { return ended->load() >= 1; });   // 30 s a net, not a measure
    EXPECT_EQ(stopped->load(), 1);   // its stop requested
    EXPECT_EQ(ended->load(), 1);     // it ran to its end
    EXPECT_EQ(rec.body(), "too slow\n");
    EXPECT_EQ(serve(s, "/default").body(), "Service Unavailable\n");
    // over a server
    http::test_server ts(s);
    auto r = ts.client().get(ts.url() + "/slow");
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 503);
    EXPECT_EQ(*r->text(), "too slow\n");
    // zero: at once
    http::server z;
    z.route("/", http::timeout(duration::zero()).wrap(slow));
    EXPECT_EQ(serve(z).status(), 503);
}

// --- real_ip ---------------------------------------------------------------------------------

namespace {
    std::string seen(const http::server& s, std::initializer_list<std::pair<const char*, const char*>> fields) {
        auto req = http::test_request("GET", "/");   // from 192.0.2.1:1234
        for (auto& f : fields) {
            req.headers().add(f.first, f.second);
        }
        http::response_recorder rec;
        rec.serve(s, req);
        return text(rec.body());
    }

    http::server behind(const http::real_ip& m) {
        http::server s;
        s.use(m);
        s.route("/", [](http::request r, http::response_writer w) {
            w.write(r.remote_endpoint().to_string());
        });
        return s;
    }
}

TEST(HttpRealIp_Tests, XForwardedFor) {
    auto s = behind(http::real_ip(net::ip_set("192.0.2.0/24, 10.0.0.0/8")));
    EXPECT_EQ(seen(s, {}), "192.0.2.1:1234");   // no field: as it came
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "203.0.113.5"}}), "203.0.113.5:0");
    // read from the right: the proxies passed over, the first one not trusted
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "198.51.100.1, 203.0.113.5, 10.1.1.1"}}), "203.0.113.5:0");
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "198.51.100.1, 203.0.113.5"}, {"X-Forwarded-For", "10.1.1.1, 10.2.2.2"}}), "203.0.113.5:0");
    // all trusted: the leftmost
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "10.9.9.9, 10.1.1.1"}}), "10.9.9.9:0");
    // garbage ends the trail at the last address known
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "203.0.113.5, unknown, 10.1.1.1"}}), "10.1.1.1:0");
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "not an address"}}), "192.0.2.1:1234");
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", " , ,"}}), "192.0.2.1:1234");
    // IPv6, a v4 with a port, a v4-mapped v6
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "2001:db8::1"}}), "[2001:db8::1]:0");
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "203.0.113.5:4711"}}), "203.0.113.5:4711");
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "::ffff:203.0.113.9"}}), "203.0.113.9:0");
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "[2001:db8::2]:8080"}}), "[2001:db8::2]:8080");
    // a peer not trusted: the field is the client's own claim, ignored
    auto strict = behind(http::real_ip(net::ip_set("10.0.0.0/8")));
    EXPECT_EQ(seen(strict, {{"X-Forwarded-For", "203.0.113.5"}}), "192.0.2.1:1234");
    // none trusted: nothing changes
    auto nobody = behind(http::real_ip(net::ip_set()));
    EXPECT_EQ(seen(nobody, {{"X-Forwarded-For", "203.0.113.5"}}), "192.0.2.1:1234");
}

TEST(HttpRealIp_Tests, Forwarded) {
    http::real_ip::options f;
    f.trusted = net::ip_set("192.0.2.0/24");
    f.forwarded = true;
    auto s = behind(http::real_ip(f));
    EXPECT_EQ(seen(s, {{"Forwarded", "for=203.0.113.60;proto=http;by=203.0.113.43"}}), "203.0.113.60:0");
    EXPECT_EQ(seen(s, {{"Forwarded", "For=\"[2001:db8:cafe::17]:4711\""}}), "[2001:db8:cafe::17]:4711");
    EXPECT_EQ(seen(s, {{"Forwarded", "for=198.51.100.1, for=203.0.113.7;proto=https"}}), "203.0.113.7:0");
    EXPECT_EQ(seen(s, {{"Forwarded", "for=198.51.100.1"}, {"Forwarded", "for=192.0.2.60"}}), "198.51.100.1:0");
    EXPECT_EQ(seen(s, {{"Forwarded", "for=\"_hidden\", for=192.0.2.43"}}), "192.0.2.43:0");
    EXPECT_EQ(seen(s, {{"Forwarded", "for=unknown"}}), "192.0.2.1:1234");
    EXPECT_EQ(seen(s, {{"Forwarded", "proto=https;host=\"a;b,c\""}}), "192.0.2.1:1234");   // no for=
    // Forwarded on: Forwarded alone, X-Forwarded-For never looked at, not
    // even when Forwarded has no for= or is missing
    EXPECT_EQ(seen(s, {{"Forwarded", "for=203.0.113.1"}, {"X-Forwarded-For", "203.0.113.2"}}), "203.0.113.1:0");
    EXPECT_EQ(seen(s, {{"Forwarded", "proto=https"}, {"X-Forwarded-For", "203.0.113.2"}}), "192.0.2.1:1234");
    EXPECT_EQ(seen(s, {{"X-Forwarded-For", "203.0.113.2"}}), "192.0.2.1:1234");
    // by default X-Forwarded-For alone: a client's own Forwarded, which a
    // proxy appending to X-Forwarded-For passes through, is not believed
    auto xff = behind(http::real_ip(net::ip_set("192.0.2.0/24")));
    EXPECT_EQ(seen(xff, {{"Forwarded", "for=203.0.113.9"}, {"X-Forwarded-For", "198.51.100.7"}}), "198.51.100.7:0");
    EXPECT_EQ(seen(xff, {{"Forwarded", "for=203.0.113.9"}}), "192.0.2.1:1234");
    // a field of the program's: that field alone, nothing else when it is missing
    http::real_ip::options o;
    o.trusted = net::ip_set("192.0.2.0/24");
    o.header = "X-Real-IP";
    auto own = behind(http::real_ip(o));
    EXPECT_EQ(seen(own, {{"Forwarded", "for=203.0.113.1"}, {"X-Forwarded-For", "203.0.113.2"}}), "192.0.2.1:1234");
    EXPECT_EQ(seen(own, {{"X-Real-IP", "203.0.113.3"}, {"X-Forwarded-For", "203.0.113.2"}}), "203.0.113.3:0");
    o.x_forwarded_for = false;
    o.header = "";
    auto off = behind(http::real_ip(o));
    EXPECT_EQ(seen(off, {{"Forwarded", "for=203.0.113.1"}, {"X-Forwarded-For", "203.0.113.2"}}), "192.0.2.1:1234");
}

// Over a server: the loopback trusted, the address the handler and the
// access log's record see
TEST(HttpRealIp_Tests, ThroughAServer) {
    http::server s;
    s.use(http::real_ip(net::ip_set("127.0.0.0/8, ::1/128")));
    s.route("/", [](http::request r, http::response_writer w) {
        w.write(r.remote_endpoint().address().to_string());
    });
    http::test_server ts(s);
    http::request req("GET", ts.url() + "/");
    req.headers().add("X-Forwarded-For", "203.0.113.77");
    auto r = ts.client().send(req);
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(*r->text(), "203.0.113.77");
    auto plain = ts.client().get(ts.url() + "/");
    ASSERT_TRUE(plain);
    EXPECT_EQ(*plain->text(), "127.0.0.1");
}
