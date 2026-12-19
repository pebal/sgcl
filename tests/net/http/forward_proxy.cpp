//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::forward_proxy: the module's own client through it (absolute-form for
// http://, CONNECT's tunnel for https:// with HTTP/1.1 and HTTP/2 to the
// origin), Proxy-Authorization and its 407, the allow rules and their 403,
// the middleware form beside the server's own routes and the handler form,
// the refusals (a target down, a target that is no host:port, CONNECT
// turned off, a dial that does not finish), bytes sent with the CONNECT,
// the tunnels counted and ended (close, the server's close, idle_timeout,
// a client that stops reading; an upgrade in absolute form as one),
// allow_address on where a name leads,
// and curl's --proxy, --proxytunnel and --proxy-user as clients of others
// (skipped without curl).
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/source_root.h>
#include <tests/net/socks5_server.h>
#include <sgcl/net/http/http.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <functional>
#include <sstream>
#include <string>
#include <mutex>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;
using sgcl_test::EchoServer;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    std::string body_of(const expected<net::http::response, io::error>& r) {
        if (!r) {
            return "<" + text(r.error().message()) + ">";
        }
        auto t = r->text();
        return t ? text(*t) : "<" + text(t.error().message()) + ">";
    }

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    net::tls::config server_tls(bool h2) {
        net::tls::config c;
        c.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        c.alpn = h2 ? vector<sgcl::string>{sgcl::string("h2"), sgcl::string("http/1.1")} : vector<sgcl::string>{sgcl::string("http/1.1")};
        return c;
    }

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    // An origin: GET /hi, a POST echo, the fields it got told back
    struct Origin {
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Origin(const optional<net::tls::config>& tls = nullopt) {
            srv.route("GET /hi", [](net::http::request req, net::http::response_writer w) {
                w.write("hi over " + req.proto() + "\n");
            });
            srv.route("POST /echo", [](net::http::request req, net::http::response_writer w) -> async::task<> {
                auto b = co_await req.async_text();
                w.write(b ? *b : sgcl::string("<no body>"));
            });
            srv.route("GET /who", [](net::http::request req, net::http::response_writer w) {
                w.write(req.header("Host") + "|" + req.header("Proxy-Authorization") + "|" + req.header("Proxy-Connection") + "|" + req.header("Via") + "|" +
                        req.header("X-Forwarded-For"));
            });
            listener = tls ? *net::tls::listen("127.0.0.1:0", *tls) : *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Origin() {
            srv.close();
            (void)serving.wait();
        }

        uint16_t port() const {
            return listener.local_endpoint().port();
        }

        sgcl::string url(const std::string& path, const char* scheme = "http", const char* host = "127.0.0.1") const {
            return sgcl::string(std::string(scheme) + "://" + host + ":" + std::to_string(port()) + path);
        }
    };

    // Options open to every client: the tests of the relay and the rules
    // are not of who is served (DESIGN 1465)
    net::http::forward_proxy::options anyone() {
        net::http::forward_proxy::options o;
        o.allow_anonymous = true;
        return o;
    }

    // The proxy served by a server of its own: as the middleware (beside a
    // route of the server's own) or as the only handler
    struct Proxy {
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        net::http::forward_proxy proxy;

        explicit Proxy(const net::http::forward_proxy::options& o = anyone(), bool as_handler = false)
        : proxy(o) {
            if (as_handler) {
                srv.route("/", proxy);
            } else {
                srv.use(proxy);
                srv.route("GET /healthz", [](net::http::request, net::http::response_writer w) {
                    w.write("the proxy's own\n");
                });
            }
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Proxy() {
            proxy.close();
            srv.close();
            (void)serving.wait();
        }

        uint16_t port() const {
            return listener.local_endpoint().port();
        }

        sgcl::string url() const {
            return sgcl::string("http://127.0.0.1:" + std::to_string(port()));
        }
    };

    // A raw client of the proxy: the request written, the head of the answer read
    std::string head_of(const net::connection& c) {
        std::string head;
        for (;;) {
            auto line = c.read_line();
            if (!line || !*line) {
                return head + "<end>";
            }
            if ((*line)->empty()) {
                return head;
            }
            head += text(**line) + "\n";
        }
    }

    // Until f holds: 30 s a net (RULES, tests under load), not a
    // measure; every caller waits for something that comes
    bool wait_for(const std::function<bool()>& f, std::chrono::milliseconds limit = 30000ms) {
        auto until = std::chrono::steady_clock::now() + limit;
        while (!f()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::sleep_for(5ms);
        }
        return true;
    }
}

TEST(HttpForwardProxy_Tests, AbsoluteFormFromTheClient) {
    Origin origin;
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    o.via = "fwd";
    Proxy proxy(o);
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(body_of(c.post(origin.url("/echo"), "text/plain", "posted")), "posted");
    // the Host of the URL, the hop's own fields not passed on, Via added, no X-Forwarded-For
    net::http::request r("GET", origin.url("/who"));
    r.set_header("Proxy-Connection", "keep-alive");
    auto res = c.send(r);
    EXPECT_EQ(body_of(res), "127.0.0.1:" + std::to_string(origin.port()) + "|||1.1 fwd|");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->header("Via"), "1.1 fwd");
    // the proxy's own route beside it, and the absolute form of the same path proxied
    net::http::client direct;
    EXPECT_EQ(body_of(direct.get(sgcl::string(text(proxy.url()) + "/healthz"))), "the proxy's own\n");
    EXPECT_EQ(body_of(direct.get(sgcl::string(text(proxy.url()) + "/hi"))), "Not Found\n");
    // an origin that is not there: 502
    auto down = c.get("http://127.0.0.1:1/hi");
    ASSERT_TRUE(down);
    EXPECT_EQ(down->status(), 502);
    (void)down->text();
}

TEST(HttpForwardProxy_Tests, TheHandlerFormTakesOnlyProxyRequests) {
    Origin origin;
    Proxy proxy(anyone(), true);
    net::http::client direct;
    auto r = direct.get(sgcl::string(text(proxy.url()) + "/hi"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status(), 400);
    (void)r->text();
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
}

TEST(HttpForwardProxy_Tests, TunnelsForHttpsWithHttp1AndHttp2) {
    for (bool h2 : {false, true}) {
        Origin origin(server_tls(h2));
        Proxy proxy;
        net::http::client c;
        c.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        c.proxy = net::http::proxy(proxy.url());
        std::string want = h2 ? "hi over HTTP/2.0\n" : "hi over HTTP/1.1\n";
        EXPECT_EQ(body_of(c.get(origin.url("/hi", "https"))), want);
        EXPECT_EQ(body_of(c.post(origin.url("/echo", "https"), "text/plain", "tunnelled")), "tunnelled");
        EXPECT_EQ(proxy.proxy.tunnels(), 1u);   // one, kept by the client's pool
        c.close_idle_connections();
        EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 0; }));
    }
}

TEST(HttpForwardProxy_Tests, CredentialsAnd407) {
    Origin origin;
    Origin secure(server_tls(false));
    net::http::forward_proxy::options o;
    static_assert(std::is_same_v<decltype(o.authenticate), function<bool(const sgcl::string&, string_view)>>);   // DESIGN 769
    o.authenticate = [](const sgcl::string& u, string_view p) {
        return u == "us@er" && p == "p:ss";
    };
    o.realm = "corp \"proxy\"";
    Proxy proxy(o);
    net::http::client c;
    c.proxy = net::http::proxy(sgcl::string("http://us%40er:p%3Ass@127.0.0.1:" + std::to_string(proxy.port())));
    EXPECT_EQ(body_of(c.get(origin.url("/who"))), "127.0.0.1:" + std::to_string(origin.port()) + "||||");   // not passed on
    c.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
    EXPECT_EQ(body_of(c.get(secure.url("/hi", "https"))), "hi over HTTP/1.1\n");
    net::http::client anonymous;
    anonymous.proxy = net::http::proxy(proxy.url());
    auto refused = anonymous.get(origin.url("/hi"));
    ASSERT_TRUE(refused);
    EXPECT_EQ(refused->status(), 407);
    EXPECT_EQ(refused->header("Proxy-Authenticate"), "Basic realm=\"corp \\\"proxy\\\"\"");
    (void)refused->text();
    net::http::client wrong;
    wrong.proxy = net::http::proxy(sgcl::string("http://us%40er:no@127.0.0.1:" + std::to_string(proxy.port())));
    auto w = wrong.get(origin.url("/hi"));
    ASSERT_TRUE(w);
    EXPECT_EQ(w->status(), 407);
    (void)w->text();
    // CONNECT without them: the tunnel refused, the client's error
    anonymous.tls.roots = c.tls.roots;
    auto t = anonymous.get(secure.url("/hi", "https"));
    EXPECT_FALSE(t);
    // by hand: a CONNECT with a scheme other than Basic
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(origin.port()) + " HTTP/1.1\r\nHost: x\r\nProxy-Authorization: Bearer abc\r\n\r\n")));
    EXPECT_EQ(head_of(raw).substr(0, 12), "HTTP/1.1 407");
}

// A proxy that records, for each connection it accepted (the client's
// port), the Proxy-Authorization of every request that came on it
namespace {
    struct CountingProxy {
        std::mutex lock;
        std::map<uint16_t, std::set<std::string>> seen;   // plain data, the test's own
        net::http::forward_proxy proxy;
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit CountingProxy(const net::http::forward_proxy::options& o)
        : proxy(o) {
            // not a coroutine: the proxy's task takes the request and the
            // writer by value (RULES 14.26)
            srv.route("/", [this, fp = proxy](net::http::request r, net::http::response_writer w) -> async::task<> {
                {
                    std::lock_guard<std::mutex> g(lock);
                    seen[r.remote_endpoint().port()].insert(text(r.header("Proxy-Authorization")));
                }
                return fp(std::move(r), std::move(w));
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~CountingProxy() {
            proxy.close();
            srv.close();
            (void)serving.wait();
        }

        size_t connections() {
            std::lock_guard<std::mutex> g(lock);
            return seen.size();
        }

        // every connection saw one Proxy-Authorization only
        bool one_password_each() {
            std::lock_guard<std::mutex> g(lock);
            for (auto& [port, auths] : seen) {
                if (auths.size() != 1) {
                    return false;
                }
            }
            return true;
        }

        sgcl::string url(const std::string& userinfo) const {
            return sgcl::string("http://" + userinfo + "@127.0.0.1:" + std::to_string(listener.local_endpoint().port()));
        }
    };

    net::http::forward_proxy::options two_users() {
        net::http::forward_proxy::options o;
        o.authenticate = [](const sgcl::string& u, string_view p) {
            return (u == "ann" && p == "pw") || (u == "ann" && p == "other") || (u == "bob" && p == "pw2");
        };
        return o;
    }
}

// DESIGN 769: the key of a proxy's password is the pool's, drawn when the
// pool is made: one client's requests through a proxy with a password reuse
// its connection (4 GETs, 1 connection), a pool of its own opens another
TEST(HttpForwardProxy_Tests, ACredentialedProxysConnectionIsReused) {
    Origin origin;
    CountingProxy proxy(two_users());
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url("ann:pw"));
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    }
    EXPECT_EQ(proxy.connections(), 1u);
    net::http::detail::ClientAccess::own_pool(c);
    for (int i = 0; i < 2; ++i) {
        EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    }
    EXPECT_EQ(proxy.connections(), 2u);
    EXPECT_TRUE(proxy.one_password_each());
}

// Two passwords never share a connection: copies of one client (one pool)
// with two passwords of one user, and two clients of two users, each
// connection the proxy accepted carrying one Proxy-Authorization only
TEST(HttpForwardProxy_Tests, TwoPasswordsNeverShareAConnection) {
    Origin origin;
    CountingProxy proxy(two_users());
    net::http::client a;
    a.proxy = net::http::proxy(proxy.url("ann:pw"));
    net::http::client same_pool = a;   // a copy shares the pool
    same_pool.proxy = net::http::proxy(proxy.url("ann:other"));
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(body_of(a.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
        EXPECT_EQ(body_of(same_pool.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    }
    EXPECT_EQ(proxy.connections(), 2u);
    net::http::client b;
    b.proxy = net::http::proxy(proxy.url("bob:pw2"));
    for (int i = 0; i < 2; ++i) {
        EXPECT_EQ(body_of(b.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
        EXPECT_EQ(body_of(a.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    }
    EXPECT_EQ(proxy.connections(), 3u);
    EXPECT_TRUE(proxy.one_password_each());
}

TEST(HttpForwardProxy_Tests, AllowRules) {
    Origin origin;
    auto echo = EchoServer::start();
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    std::atomic<int> asked = 0;
    sgcl::string allowed = sgcl::string("127.0.0.1:" + std::to_string(origin.port()));
    o.allow = [&asked, allowed](const net::endpoint& client, const sgcl::string& target) {
        ++asked;
        return client.address().is_loopback() && (target == allowed || target == "example.invalid:80");
    };
    Proxy proxy(o);
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    auto r = c.get(sgcl::string("http://127.0.0.1:" + std::to_string(echo->port()) + "/"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status(), 403);
    (void)r->text();
    // the scheme's port when the URL names none
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw.write(sgcl::string("GET http://example.invalid/x HTTP/1.1\r\nHost: example.invalid\r\nConnection: close\r\n\r\n")));
    EXPECT_EQ(head_of(raw).substr(0, 12), "HTTP/1.1 502");   // allowed, and not found
    auto raw2 = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw2.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw2).substr(0, 12), "HTTP/1.1 403");
    EXPECT_EQ(asked.load(), 4);
    echo->listener.close();
}

// An IPv6 origin: the rule sees its host in brackets, for a URL as for a CONNECT
TEST(HttpForwardProxy_Tests, AllowSeesIpv6InBrackets) {
    net::http::server origin_srv;
    origin_srv.route("GET /hi", [](net::http::request, net::http::response_writer w) {
        w.write("six\n");
    });
    auto l = net::tcp::listen("[::1]:0");
    if (!l) {
        GTEST_SKIP() << "no IPv6 loopback";
    }
    auto serving = async::spawn(origin_srv.async_serve(*l));
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    std::mutex m;
    std::vector<std::string> seen;
    o.allow = [&](const net::endpoint&, const sgcl::string& target) {
        std::lock_guard g(m);
        seen.push_back(text(target));
        return true;
    };
    Proxy proxy(o);
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    const std::string at = "[::1]:" + std::to_string(l->local_endpoint().port());
    EXPECT_EQ(body_of(c.get(sgcl::string("http://" + at + "/hi"))), "six\n");
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw.write(sgcl::string("CONNECT " + at + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw), "HTTP/1.1 200 Connection Established\n");
    {
        std::lock_guard g(m);
        ASSERT_EQ(seen.size(), 2u);
        EXPECT_EQ(seen[0], at);
        EXPECT_EQ(seen[1], at);
    }
    (void)raw.close();
    origin_srv.close();
    (void)serving.wait();
}

// net-h2ws 15: allow sees the target as the client wrote it; allow_address
// sees the addresses a name leads to, before a connection is made: a
// CONNECT and an absolute-form request to "localhost" refused (403) by a
// rule that refuses the loopback, let through by one that lets 127.0.0.1
// through: ::1, where another test's or program's listener may hold the
// port, is refused before any attempt, so the dial reaches the origin and
// the echo on 127.0.0.1 alone (DESIGN 1482)
TEST(HttpForwardProxy_Tests, AllowAddressSeesWhereANameLeads) {
    Origin origin;
    auto echo = EchoServer::start();
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    std::atomic<int> asked = 0;
    o.allow_address = [&asked](const net::endpoint& to) {
        ++asked;
        return !to.address().is_loopback();
    };
    Proxy proxy(o);
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    // lint-rules-grep: ok the rule over the name's addresses is the point; ::1 refused by it before any attempt (DESIGN 1482)
    ASSERT_TRUE(raw.write(sgcl::string("CONNECT localhost:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw).substr(0, 12), "HTTP/1.1 403");
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    // lint-rules-grep: ok the rule over the name's addresses is the point; ::1 refused by it before any attempt (DESIGN 1482)
    auto r = c.get(origin.url("/hi", "http", "localhost"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 403);
    (void)r->text();
    EXPECT_GE(asked.load(), 2);
    net::http::forward_proxy::options open;
    open.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    open.allow_address = [](const net::endpoint& to) { return to.address().unmap() == net::ip_address::loopback_v4(); };
    Proxy loopback(open);
    net::http::client c2;
    c2.proxy = net::http::proxy(loopback.url());
    // lint-rules-grep: ok the rule over the name's addresses is the point; ::1 refused by it before any attempt (DESIGN 1482)
    EXPECT_EQ(body_of(c2.get(origin.url("/hi", "http", "localhost"))), "hi over HTTP/1.1\n");
    auto raw2 = net::tcp::connect(loopback.listener.local_endpoint()).value();
    // lint-rules-grep: ok the rule over the name's addresses is the point; ::1 refused by it before any attempt (DESIGN 1482)
    ASSERT_TRUE(raw2.write(sgcl::string("CONNECT localhost:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw2), "HTTP/1.1 200 Connection Established\n");
    (void)raw2.close();
    echo->listener.close();
}

// The tunnel's twin of net-conn 4: a client that never reads what the
// origin sends stalls the proxy's write to it; past idle_timeout the tunnel
// ends (it stayed for good)
TEST(HttpForwardProxy_Tests, ATunnelToAClientThatDoesNotReadEnds) {
    auto target = net::tcp::listen("127.0.0.1:0").value();
    auto flooding = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        vector<byte> block(1 << 20, byte('x'));
        for (int i = 0; i < 256; ++i) {
            if (!co_await c->async_write(block.as_slice())) {
                break;
            }
        }
        (void)c->close();
    }(target));
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    o.idle_timeout = 200ms;
    Proxy proxy(o);
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(target.local_endpoint().port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw), "HTTP/1.1 200 Connection Established\n");
    EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 0; }));
    (void)raw.close();
    (void)target.close();
    flooding.wait();
}

// The unspecified address reaches this machine: a rule on addresses that
// refuses the loopback refuses it too (0.0.0.0 passed is_loopback and
// connected to the loopback's listener)
TEST(HttpForwardProxy_Tests, TheUnspecifiedAddressIsNoWayRoundARule) {
    auto echo = EchoServer::start();
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    o.allow_address = [](const net::endpoint& to) { return !to.address().is_loopback(); };
    Proxy proxy(o);
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw.write(sgcl::string("CONNECT 0.0.0.0:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw).substr(0, 12), "HTTP/1.1 403");
    auto raw6 = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw6.write(sgcl::string("CONNECT [::]:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw6).substr(0, 12), "HTTP/1.1 403");
    echo->listener.close();
}

// With allow_address the requests in absolute form go through a pool of the
// proxy's own: a connection to the origin the program's client made (and
// keeps idle) is not reused past the rule (it was: the pool was shared)
TEST(HttpForwardProxy_Tests, ARuleOnAddressesKeepsAPoolOfItsOwn) {
    Origin origin;
    net::http::client shared;
    shared.proxy = net::http::proxy();   // none, whatever the environment says
    auto first = shared.get(origin.url("/hi"));
    ASSERT_TRUE(first) << text(first.error().message());
    EXPECT_EQ(first->status(), 200);
    (void)first->text();   // read whole: the connection goes back to the pool
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    o.client = shared;
    o.allow_address = [](const net::endpoint& to) { return !to.address().is_loopback(); };
    Proxy proxy(o);
    net::http::client c;
    c.proxy = net::http::proxy(proxy.url());
    auto r = c.get(origin.url("/hi"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->status(), 403);
    (void)r->text();
}

// An upgrade in absolute form is a tunnel too: a client that stops reading
// what the origin sends after its 101 ends it past idle_timeout, the
// origin's write failing (it stalled for good: the pipe had no limit)
namespace {
    std::atomic<bool> flood_ended = false;   // the origin's flood after its 101 ended (a write failed)
}

TEST(HttpForwardProxy_Tests, AnUpgradedRequestToAClientThatDoesNotReadEnds) {
    flood_ended = false;
    net::http::test_server origin([](net::http::request r, net::http::response_writer w) -> async::task<> {
        if (r.header("Upgrade") != "shout") {
            w.error(400);
            co_return;
        }
        auto taken = w.hijack();
        if (!taken) {
            co_return;
        }
        auto c = taken->first;
        (void)co_await c.async_write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n");
        vector<byte> block(1 << 20, byte('x'));
        for (int i = 0; i < 256; ++i) {   // far more than the buffers on the way hold
            if (!co_await c.async_write(block.as_slice())) {
                break;
            }
        }
        flood_ended = true;
        (void)co_await c.async_close();
    });
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    o.idle_timeout = 200ms;
    Proxy proxy(o);
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    const std::string target = "http://127.0.0.1:" + std::to_string(origin.endpoint().port()) + "/u";
    ASSERT_TRUE(raw.write(sgcl::string("GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n")));
    EXPECT_TRUE(wait_for([&] { return flood_ended.load(); }));   // never read here
    (void)raw.close();
}

// An upgrade in absolute form is a tunnel: counted by tunnels() and ended by
// close() and by the server's close (it was neither: tunnels() stayed 0 and
// the pipe outlived both)
TEST(HttpForwardProxy_Tests, AnUpgradedRequestIsCountedAndEndedAsATunnel) {
    net::http::test_server origin([](net::http::request, net::http::response_writer w) -> async::task<> {
        auto taken = w.hijack();
        if (!taken) {
            co_return;
        }
        auto c = taken->first;
        (void)co_await c.async_write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n");
        sgcl::vector<byte> b(512);   // an async read keeps its buffer: a managed one
        for (;;) {   // until the proxy ends the pipe
            auto got = co_await c.async_read(b.as_slice());
            if (!got || *got == 0) {
                break;
            }
        }
        (void)co_await c.async_close();
    });
    const std::string target = "http://127.0.0.1:" + std::to_string(origin.endpoint().port()) + "/u";
    auto upgrade = [&](const Proxy& p) {
        auto raw = net::tcp::connect(p.listener.local_endpoint()).value();
        EXPECT_TRUE(raw.write(sgcl::string("GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n")));
        EXPECT_EQ(head_of(raw).substr(0, 12), "HTTP/1.1 101");
        return raw;
    };
    auto ended = [](const net::connection& raw) {   // its end or an error, not the deadline
        byte b[1];
        raw.set_read_deadline(clock::now() + 30s);   // a net (RULES, tests under load), not a measure
        auto r = raw.read(b);
        return r ? *r == 0 : !r.error().is_timeout();
    };
    {
        Proxy proxy;
        auto a = upgrade(proxy);
        EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 1; }));
        proxy.proxy.close();
        EXPECT_TRUE(ended(a));
        EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 0; }));
        (void)a.close();
    }
    {
        Proxy proxy;
        auto a = upgrade(proxy);
        proxy.srv.close();
        EXPECT_TRUE(ended(a));
        EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 0; }));
        (void)a.close();
    }
}

namespace {
    // A target (or an origin past its 101) that sends far more than the
    // buffers on the way hold and reads everything sent to it, until
    // either fails
    async::task<> flood_and_drain(net::connection c) {
        auto draining = async::spawn([](net::connection from) -> async::task<> {
            vector<byte> room(1 << 16);
            for (;;) {
                auto r = co_await from.async_read(room.as_slice());
                if (!r || *r == 0) {
                    break;
                }
            }
        }(c));
        vector<byte> block(1 << 20, byte('x'));
        for (int i = 0; i < 256; ++i) {
            if (!co_await c.async_write(block.as_slice())) {
                break;
            }
        }
        (void)c.close();
        co_await draining;
    }

    // The client keeps sending, a block every 20 ms, and never reads: true
    // when a write fails or `ended` holds within 30 s (a net, RULES,
    // tests under load, not a measure)
    bool sending_until_ended(const net::connection& c, const std::function<bool()>& ended) {
        vector<byte> up(1024, byte('u'));
        auto until = std::chrono::steady_clock::now() + 30s;
        while (std::chrono::steady_clock::now() < until) {
            if (ended() || !c.write(up.as_slice())) {
                return true;
            }
            std::this_thread::sleep_for(20ms);
        }
        return false;
    }
}

// The twins with the other way busy: the client keeps sending (the target
// reads it all) and never reads what comes back. Activity stays fresh, so
// only the stalled write's own deadline ends the tunnel (without it the
// tunnel lasted as long as the client sent), a CONNECT's and an upgrade's
TEST(HttpForwardProxy_Tests, ATunnelToAClientThatSendsButDoesNotReadEnds) {
    auto target = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            co_await flood_and_drain(*c);
        }
    }(target));
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    o.idle_timeout = 200ms;
    Proxy proxy(o);
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    ASSERT_TRUE(raw.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(target.local_endpoint().port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
    EXPECT_EQ(head_of(raw), "HTTP/1.1 200 Connection Established\n");
    EXPECT_TRUE(sending_until_ended(raw, [&] { return proxy.proxy.tunnels() == 0; }));
    (void)raw.close();
    (void)target.close();
    serving.wait();
}

TEST(HttpForwardProxy_Tests, AnUpgradedRequestToAClientThatSendsButDoesNotReadEnds) {
    net::http::test_server origin([](net::http::request, net::http::response_writer w) -> async::task<> {
        auto taken = w.hijack();
        if (!taken) {
            co_return;
        }
        auto c = taken->first;
        if (co_await c.async_write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n")) {
            co_await flood_and_drain(c);
        }
    });
    net::http::forward_proxy::options o;
    o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
    o.idle_timeout = 200ms;
    Proxy proxy(o);
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    const std::string target = "http://127.0.0.1:" + std::to_string(origin.endpoint().port()) + "/u";
    ASSERT_TRUE(raw.write(sgcl::string("GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n")));
    EXPECT_EQ(head_of(raw).substr(0, 12), "HTTP/1.1 101");
    EXPECT_TRUE(sending_until_ended(raw, [&] { return proxy.proxy.tunnels() == 0; }));
    (void)raw.close();
}

TEST(HttpForwardProxy_Tests, ARawTunnelAndBytesSentWithTheConnect) {
    auto echo = EchoServer::start();
    Proxy proxy;
    auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
    // the CONNECT and the first bytes of the tunnel in one write
    ASSERT_TRUE(raw.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\nearly")));
    EXPECT_EQ(head_of(raw), "HTTP/1.1 200 Connection Established\n");
    std::string got(5, '\0');
    ASSERT_TRUE(raw.read_full(span<byte>(reinterpret_cast<byte*>(got.data()), 5)));
    EXPECT_EQ(got, "early");
    ASSERT_TRUE(raw.write(sgcl::string("later")));
    ASSERT_TRUE(raw.read_full(span<byte>(reinterpret_cast<byte*>(got.data()), 5)));
    EXPECT_EQ(got, "later");
    EXPECT_EQ(proxy.proxy.tunnels(), 1u);
    // the client's half close: the echo ends, and the tunnel with it
    ASSERT_TRUE(raw.close_write());
    byte b[1];
    EXPECT_EQ(raw.read(b).value(), 0u);
    EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 0; }));
    echo->listener.close();
}

TEST(HttpForwardProxy_Tests, Refusals) {
    auto echo = EchoServer::start();
    {
        Proxy proxy;
        auto ask = [&](const std::string& request) {
            auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
            EXPECT_TRUE(raw.write(sgcl::string(request)));
            return head_of(raw).substr(0, 12);
        };
        EXPECT_EQ(ask("CONNECT 127.0.0.1:1 HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 502");   // refused
        EXPECT_EQ(ask("CONNECT nohost HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 400");
        EXPECT_EQ(ask("CONNECT 127.0.0.1:0 HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 400");
        EXPECT_EQ(ask("CONNECT 127.0.0.1:65536 HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 400");
        EXPECT_EQ(ask("CONNECT ::1:80 HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 400");   // an IPv6 host without brackets
        EXPECT_EQ(ask("CONNECT [::1]:1 HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 502");
        EXPECT_EQ(ask("GET ftp://example.com/x HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 400");
        EXPECT_EQ(ask("GET http://127.0.0.1:0/x HTTP/1.1\r\nHost: x\r\n\r\n"), "HTTP/1.1 400");   // no port to reach
    }
    {
        net::http::forward_proxy::options o;
        o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
        o.connect = false;
        Proxy proxy(o);
        auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
        ASSERT_TRUE(raw.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
        auto head = head_of(raw);
        EXPECT_EQ(head.substr(0, 12), "HTTP/1.1 405");
        EXPECT_NE(head.find("Allow: "), std::string::npos);
    }
    {
        // a dial of the program's: used for CONNECT, ended by the timeout
        net::http::forward_proxy::options o;
        o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
        std::atomic<int> dials = 0;
        o.dial = [&dials](sgcl::string target, async::stop_token stop) -> async::task<expected<net::connection, io::error>> {
            ++dials;
            if (target.as_string_view().starts_with("slow")) {
                co_await stop.stopped();
                co_return unexpected(io::error(std::make_error_code(std::errc::operation_canceled), "dial", target));
            }
            co_return co_await net::tcp::async_connect(target);
        };
        o.timeout = 200ms;
        Proxy proxy(o);
        auto raw = net::tcp::connect(proxy.listener.local_endpoint()).value();
        ASSERT_TRUE(raw.write(sgcl::string("CONNECT slow.invalid:443 HTTP/1.1\r\nHost: x\r\n\r\n")));
        EXPECT_EQ(head_of(raw).substr(0, 12), "HTTP/1.1 504");
        // the dial that connects, through a proxy of the same dial with a
        // timeout of a minute: one of 200 ms could end a connect a loaded
        // machine made late (504 for a dial that works: RULES, tests
        // under load); the slow dial above is what the timeout ends
        o.timeout = 60s;
        Proxy patient(o);
        auto raw2 = net::tcp::connect(patient.listener.local_endpoint()).value();
        ASSERT_TRUE(raw2.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\nping")));
        EXPECT_EQ(head_of(raw2), "HTTP/1.1 200 Connection Established\n");
        std::string got(4, '\0');
        ASSERT_TRUE(raw2.read_full(span<byte>(reinterpret_cast<byte*>(got.data()), 4)));
        EXPECT_EQ(got, "ping");
        EXPECT_EQ(dials.load(), 2);
    }
    echo->listener.close();
}

// A tunnel ends with close(), with the server's close, and when silent idle_timeout
TEST(HttpForwardProxy_Tests, TunnelsEnded) {
    auto echo = EchoServer::start();
    auto open = [&](const Proxy& p) {
        auto raw = net::tcp::connect(p.listener.local_endpoint()).value();
        EXPECT_TRUE(raw.write(sgcl::string("CONNECT 127.0.0.1:" + std::to_string(echo->port()) + " HTTP/1.1\r\nHost: x\r\n\r\n")));
        EXPECT_EQ(head_of(raw), "HTTP/1.1 200 Connection Established\n");
        return raw;
    };
    // its end or an error, not the deadline (30 s, a net: RULES,
    // tests under load, not a measure); a read that only timed out counted
    // as an end before, so a tunnel never ended passed
    auto ended = [](const net::connection& raw) {
        byte b[1];
        raw.set_read_deadline(clock::now() + 30s);
        auto r = raw.read(b);
        return r ? *r == 0 : !r.error().is_timeout();
    };
    {
        Proxy proxy;
        auto a = open(proxy);
        auto b = open(proxy);
        EXPECT_EQ(proxy.proxy.tunnels(), 2u);
        proxy.proxy.close();
        EXPECT_TRUE(ended(a));
        EXPECT_TRUE(ended(b));
        EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 0; }));
    }
    {
        Proxy proxy;
        auto a = open(proxy);
        proxy.srv.close();
        EXPECT_TRUE(ended(a));
        EXPECT_TRUE(wait_for([&] { return proxy.proxy.tunnels() == 0; }));
    }
    {
        net::http::forward_proxy::options o;
        o.allow_anonymous = true;   // open: a test of the relay and the rules, not of who is served (DESIGN 1465)
        o.idle_timeout = 150ms;
        Proxy proxy(o);
        auto t0 = clock::now();   // before the tunnel's idle time is armed, so that the bound cannot read short
        auto a = open(proxy);
        EXPECT_TRUE(ended(a));
        EXPECT_GE(clock::now() - t0, duration(100ms));   // not before idle_timeout (150 ms)
    }
    echo->listener.close();
}

TEST(HttpForwardProxy_Tests, Curl) {
    if (!have("curl")) {
        GTEST_SKIP() << "no curl on this machine";
    }
    Origin origin;
    Origin secure(server_tls(false));
    net::http::forward_proxy::options o;
    o.authenticate = [](const sgcl::string& u, string_view p) {
        return u == "alice" && p == "secret";
    };
    Proxy proxy(o);
    const std::string px = " --proxy " + text(proxy.url()) + " ";
    EXPECT_EQ(run("curl -s --max-time 30" + px + "--proxy-user alice:secret " + text(origin.url("/hi"))), "hi over HTTP/1.1\n");
    // --proxytunnel: http:// through CONNECT as well
    EXPECT_EQ(run("curl -s --max-time 30 --proxytunnel" + px + "--proxy-user alice:secret " + text(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(run("curl -s --max-time 30 --cacert '" + testdata("ca.pem") + "'" + px + "--proxy-user alice:secret " + text(secure.url("/hi", "https"))),
              "hi over HTTP/1.1\n");
    EXPECT_EQ(run("curl -s -o /dev/null -w '%{http_code}' --max-time 30" + px + text(origin.url("/hi"))), "407");
    EXPECT_EQ(run("curl -s -o /dev/null -w '%{http_code}' --max-time 30" + px + "--proxy-user alice:wrong " + text(origin.url("/hi"))), "407");
    EXPECT_EQ(run("curl -s -X POST --data-binary posted --max-time 30" + px + "--proxy-user alice:secret " + text(origin.url("/echo"))), "posted");
}
